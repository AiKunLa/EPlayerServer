#include "LogServer.h"
#include <sys/stat.h>  // 用于 mkdir
#include <chrono>      // 用于获取高精度时间
#include <cstdio>      // 用于 snprintf, fwrite
#include <ctime>       // 用于 localtime_r
#include <cstdarg>

// =========================================================================
// CLogServer 类实现（服务端：负责接收日志并落盘）
// =========================================================================

/**
 * 构造函数
 * 注意：初始化列表的顺序应当与头文件中成员变量声明的顺序一致，避免警告。
 * 将后台线程绑定到 ThreadFunc 成员函数，并将 this 指针传进去。
 */
CLogServer::CLogServer() : m_thread(&CLogServer::ThreadFunc, this), m_server(NULL), m_file(nullptr) {
    // 按时间生成日志文件名（使用下划线分隔，避免文件名带空格导致 Linux 命令解析出错）
    m_path = "./log/" + GetTimeStr() + ".log";
}

/**
 * 析构函数：确保对象销毁时，底层的线程、Socket、文件句柄全部安全释放
 */
CLogServer::~CLogServer() {
    Close();
}

/**
 * 启动日志服务（初始化资源并拉起后台线程）
 */
int CLogServer::Start() {
    printf("[日志服务端启动] 正在初始化日志服务...\n");

    // 防止重复启动
    if (m_server != NULL) {
        printf("[日志服务端启动] 失败：服务已经启动，无需重复启动。\n");
        return -1;
    }

    // 检查 log 目录是否存在（W_OK 可写，R_OK 可读），不存在则创建
    if (access("log", W_OK | R_OK) != 0) {
        printf("[日志服务端启动] 警告：log 目录不存在或权限不足，尝试创建...\n");
        // 0755 权限：所有者可读写执行，组用户和其他用户可读可执行
        mkdir("log", 0755);
    }

    // "w+" 模式：读写打开，若文件存在则清空内容，不存在则创建
    m_file = fopen(m_path.c_str(), "w+");
    if (!m_file) {
        printf("[日志服务端启动] 失败：无法打开日志文件！路径: %s\n", m_path.c_str());
        return -2; // 文件打开失败
    }
    printf("[日志服务端启动] 成功：日志文件已打开，路径: %s\n", m_path.c_str());

    // 创建 Epoll 实例，参数 1 表示监听的最大事件数（根据实际业务并发量可调整）
    int ret = m_epoll.Create(1);
    if (ret != 0) {
        printf("[日志服务端启动] 失败：Epoll 创建失败！错误码: %d\n", ret);
        return -2;
    }
    printf("[日志服务端启动] 成功：Epoll 实例已创建。\n");

    // 创建本地 Unix Domain Socket 服务端
    m_server = new CLocalSocket();
    if (m_server == NULL) {
        printf("[日志服务端启动] 失败：Socket 对象分配内存失败！\n");
        Close();
        return -3;
    }

    // 初始化服务端 Socket，绑定到指定的本地路径 "./log/server.sock"
    // 注意：服务端和客户端（Trace 函数）使用的路径必须完全一致！
    ret = m_server->Init(CSockParam("./log/server.sock", (int)SOCK_ISSERVER));
    if (ret != 0) {
        printf("[日志服务端启动] 失败：Socket 初始化(Bind/Listen)失败！错误码: %d\n", ret);
        Close();
        return -4;
    }
    printf("[日志服务端启动] 成功：本地 Socket 已初始化，监听路径: ./log/server.sock\n");

    // 【关键修复步骤】将监听 Socket 加入 Epoll 监听
    ret = m_epoll.Add(*m_server, EpollData((void*)m_server), EPOLLIN | EPOLLERR);
    if (ret != 0) {
        printf("[日志服务端启动] 失败：监听 Socket 加入 Epoll 失败！错误码: %d\n", ret);
        Close();
        return -5;
    }
    printf("[日志服务端启动] 成功：监听 Socket 已加入 Epoll 事件监听。\n");

    // 启动后台线程，开始执行 ThreadFunc
    ret = m_thread.Start();
    if (ret != 0) {
        printf("[日志服务端启动] 失败：后台线程启动失败！错误码: %d\n", ret);
        Close();
        return -6;
    }
    printf("[日志服务端启动] 成功：后台接收线程已拉起。\n");

    printf("[日志服务端启动] ================= 启动完成 =================\n");
    return 0; // 启动成功
}
/**
 * 服务端后台工作线程：基于 Epoll 的 IO 多路复用
 * 职责：接收各个业务线程发来的日志数据，并统一写入磁盘文件
 */
int CLogServer::ThreadFunc() {
    EPEvents events;
    // 使用 map 管理所有已连接的客户端 Socket，防止内存泄漏
    std::map<int, CSocketBase*> mapClients;

    printf("[日志服务端] 后台日志接收线程已启动，开始监听...\n");

    // 只要线程句柄有效、Epoll 有效、服务端 Socket 有效，就持续监听
    while (m_thread.isValid() && (m_epoll != -1) && (m_server != NULL)) {
        // 阻塞等待事件发生，超时时间 1 秒（用于定期检查循环条件）
        size_t ret = m_epoll.WaitEvents(events, 1);

        if (ret < 0) {
            printf("[日志服务端] Epoll 发生严重错误，退出监听线程！错误码: %zd\n", ret);
            break; // Epoll 发生严重错误，退出线程
        }

        if (ret > 0) {
            printf("[日志服务端] 触发事件数: %zu\n", ret);

            // 遍历本次触发的所有事件
            for (size_t i = 0; i < ret; i++) {
                // 遇到 Socket 错误，直接中断本次处理（后续依赖客户端的断开检测来清理）
                if (events[i].events & EPOLLERR) {
                    printf("[日志服务端] 警告：检测到 EPOLLERR 事件，跳过当前事件处理。\n");
                    break;
                }

                // 【场景一：服务端监听 Socket 触发】说明有新的业务线程连接进来了
                if (events[i].data.ptr == m_server) {
                    CSocketBase* pClient = NULL;
                    // Link 负责 accept 新连接，并把新的客户端 Socket 赋给 pClient
                    int linkRet = m_server->Link(&pClient);
                    if (linkRet < 0) {
                        printf("[日志服务端] 接收新连接失败，错误码: %d\n", linkRet);
                        continue;
                    }

                    // 记录到 map 中，方便后续清理
                    // 假设 CSocketBase 有获取 fd 或标识的方法，这里直接打印指针地址作为标识
                    printf("[日志服务端] 有新的业务线程(客户端)连入! 客户端句柄: %p\n", (void*)pClient);
                    mapClients[*pClient] = pClient;

                    // 将新客户端的 Socket 注册进 Epoll，监听其可读事件 (EPOLLIN) 和错误事件 (EPOLLERR)
                    m_epoll.Add(*pClient, EpollData((void*)pClient), EPOLLIN | EPOLLERR);
                }
                // 【场景二：客户端 Socket 触发】说明有日志数据到达
                else {
                    CSocketBase* pClient = (CSocketBase*)events[i].data.ptr;
                    if (pClient != NULL) {
                        // 预分配 1MB 缓冲区接收数据
                        Buffer data(1024 * 1024);
                        int r = pClient->Recv(data);

                        if (r > 0) {
                            // 成功接收到数据，写入本地文件
                            printf("[日志服务端] 收到日志数据, 大小: %d 字节.\n", r);
                            WriteLog(data);
                        }
                        else if (r == 0) {
                            // r == 0 表示对端（客户端）正常关闭了连接（比如线程退出、Socket析构）
                            printf("[日志服务端] 客户端正常断开连接 (r=0)。句柄: %p\n", (void*)pClient);
                            mapClients[*pClient] = NULL;
                            delete pClient;
                        }
                        else { // r < 0
                            // ⚠️【核心修复点】：判断 errno
                            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                                // 只是当前没有数据可读，不影响后续，千万不要断开连接！
                                continue;
                            }
                            // 其他错误（比如 ECONNRESET 连接被重置），才真的需要清理
                            printf("[日志服务端] 客户端发生网络错误! 句柄: %p, 返回值: %d, errno: %d\n", (void*)pClient, r, errno);
                            mapClients[*pClient] = NULL;
                            delete pClient;
                        }
                    }
                }
            }
        }
    }

    printf("[日志服务端] 监听线程即将退出，正在清理剩余客户端...\n");
    // 线程即将退出（如程序关闭），清理所有还活着的客户端，防止内存泄漏
    for (auto& pair : mapClients) {
        if (pair.second) {
            printf("[日志服务端] 清理残留客户端句柄: %p\n", (void*)pair.second);
            delete pair.second;
        }
    }

    printf("[日志服务端] 后台日志接收线程已安全退出。\n");
    return 0;
}
/**
 * 关闭服务，释放所有底层资源
 */
int CLogServer::Close() {
    // 1. 先释放监听服务端的 Socket
    if (m_server != NULL) {
        CSocketBase* p = m_server;
        m_server = NULL;
        delete p;
    }
    // 2. 关闭 Epoll
    m_epoll.Close();

    // 3. 停止后台线程（会等待线程执行完毕退出）
    m_thread.Stop();

    // 4. 关闭日志文件句柄
    if (m_file != NULL) {
        fclose(m_file);
        m_file = NULL;
    }
    return 0;
}

/**
 * 【对外核心接口】发送日志
 * 供各个业务线程（客户端）调用
 */
void CLogServer::Trace(const LogInfo& info) {
    // static thread_local：极其关键的设计！
    // 因为日志发送是高频操作，如果多个线程共享一个 Socket，就需要加锁，严重影响性能。
    // 使用 thread_local，每个业务线程会独立创建一个 CLocalSocket 实例，互不干扰，实现无锁并发。
    static thread_local CLocalSocket client;
    static thread_local bool init = false; // 标记当前线程是否已经初始化过连接
    if (!init) {
        printf("[日志调试] 线程(0x%lx) 尝试连接日志服务端...\n", (unsigned long)pthread_self());
        // 首次调用时，与日志服务端建立 Socket 连接
        int ret = client.Init(CSockParam("./log/server.sock", 0));
        
        if (ret != 0) {
            printf("[日志调试] 线程(0x%lx) 连接失败! 错误码: %d\n", (unsigned long)pthread_self(), ret);
            // ⚠️ 绝对不能抛出异常或让程序崩溃！日志服务连不上，业务也得继续跑。
            // 这里直接静默返回，丢弃这条日志。
            return;
        }
        client.Link();
        init = true;
        printf("[日志调试] 线程(0x%lx) 连接服务端成功!\n", (unsigned long)pthread_self());
    }

    const Buffer& buf = info;

    // 【调试点 4】：打印准备发送的具体内容（方便核对日志内容对不对）
    // %zu 是 size_t 的标准占位符
    printf("[日志调试] 线程(0x%lx) 发送日志 (%zu 字节):\n%s\n",
        (unsigned long)pthread_self(), buf.size(), buf.c_str());

    // 发送日志。此时 info 会通过头文件中定义的 operator const Buffer&() 隐式转换为 Buffer
    //printf("data=%s\n", __FILE__, __LINE__, __FUNCTION__, info);
    // 发送日志
    int sendRet = client.Send(info);

    printf("[日志调试] 线程(0x%lx) 发送结果: %d\n", (unsigned long)pthread_self(), sendRet);
}

/**
 * 获取当前时间字符串，精确到毫秒
 * 返回格式：2023-10-01_12-00-00_123
 */
Buffer CLogServer::GetTimeStr() {
    char buf[64];
    // 使用 C++11 的 chrono 库替代已废弃的 ftime
    auto now = std::chrono::system_clock::now();
    auto time_t_now = std::chrono::system_clock::to_time_t(now);
    // 取出毫秒部分
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()) % 1000;

    struct tm tm_now;
    // localtime_r 是线程安全版，避免多线程同时打印日志时时间错乱
    localtime_r(&time_t_now, &tm_now);

    // 格式化输出（%03d 补零，确保对齐）
    snprintf(buf, sizeof(buf), "%04d-%02d-%02d_%02d-%02d-%02d_%03d",
        tm_now.tm_year + 1900, tm_now.tm_mon + 1, tm_now.tm_mday,
        tm_now.tm_hour, tm_now.tm_min, tm_now.tm_sec, (int)ms.count());

    return Buffer(buf);
}

/**
 * 将日志字符串写入本地文件
 */
int CLogServer::WriteLog(const Buffer& data) {
    //printf("写入数据： %s(%d):<%s> data=%s\n", __FILE__, __LINE__, __FUNCTION__, data);
    if (m_file != NULL) {
        fwrite(data.c_str(), 1, data.size(), m_file);
        // fflush：强制刷新缓冲区。
        // 即使程序发生崩溃（Segmentation Fault），也能确保已经接收到的日志立刻落盘，不会丢失。
        fflush(m_file);
    }
    return 0;
}

// =========================================================================
// LogInfo 类实现（客户端：负责日志内容的组装）
// =========================================================================

/**
 * 构造函数1：支持 C 风格的可变参数格式化（如 TRACEI("id=%d", id)）
 */
LogInfo::LogInfo(const char* file, int line, const char* func, pid_t pid, pthread_t tid, int level, const char* fmt, ...) : bAuto(true) {
    FormatHeader(file, line, func, pid, tid, level);

    if (fmt) {
        va_list args;
        va_start(args, fmt);
        // 【防御性编程】：VS 环境下建议用 _vscprintf，但在标准 C++ 中 vsnprintf 更通用
        // 第一次探测：传入 nullptr 和 0，返回格式化后所需的真实长度（不含 \0）
        int size = vsnprintf(nullptr, 0, fmt, args);
        va_end(args);

        if (size > 0) {
            std::vector<char> buf(size + 1); // 多分配 1 字节给 '\0'
            va_start(args, fmt);
            // 第二次探测：真正进行格式化，将内容写入 vector 的缓冲区
            vsnprintf(buf.data(), buf.size(), fmt, args);
            va_end(args);
            // 追加到最终的 Buffer 中（此时不包含末尾的 '\0'）
            m_buf.append(buf.data(), size);
        }
    }
}

/**
 * 构造函数2：支持流式输出（如 LOGI << "hello" << 123）
 */
LogInfo::LogInfo(const char* file, int line, const char* func, pid_t pid, pthread_t tid, int level) : bAuto(true) {
    FormatHeader(file, line, func, pid, tid, level);
}

/**
 * 构造函数3：支持二进制内存导出（如 DUMPI(pData, size)）
 */
LogInfo::LogInfo(const char* file, int line, const char* func, pid_t pid, pthread_t tid, int level, void* pData, size_t nSize) : bAuto(true) {
    FormatHeader(file, line, func, pid, tid, level);
    if (pData && nSize > 0) {
        AppendHex(pData, nSize);
    }
}

/**
 * 析构函数：对象销毁时，自动触发日志发送
 * 这是 RAII 设计模式的完美体现：用完即走，不需要手动调用发送函数
 */
LogInfo::~LogInfo() {
    if (bAuto && !m_buf.empty()) {
        // 调用服务端的静态方法，将自身传进去
        CLogServer::Trace(*this);
    }
}

/**
 * 格式化日志头：文件(行号):[级别][时间戳]<进程ID-线程ID>(函数名)
 */
void LogInfo::FormatHeader(const char* file, int line, const char* func, pid_t pid, pthread_t tid, int level) {
    const char* sLevel[] = { "INFO", "DEBUG", "WARNING", "ERROR", "FATAL" };
    // 边界检查：防止上层传入的 level 超出枚举范围导致数组越界（UB）
    const char* lv = (level >= 0 && level < 5) ? sLevel[level] : "UNKNOWN";

    m_buf = file;
    m_buf += "(" + std::to_string(line) + "):[" + lv + "][" + CLogServer::GetTimeStr() + "]<";
    m_buf += std::to_string(pid) + "-" + std::to_string((unsigned long)tid) + ">(" + func + ") ";
}

/**
 * 追加十六进制内存数据格式化（常用于 Dump 内存块，排查网络包/文件数据）
 */
void LogInfo::AppendHex(const void* pData, size_t nSize) {
    // 转为 unsigned char*，方便逐字节读取，避免有符号 char 负数导致格式化出现 ffffffXX
    const unsigned char* p = static_cast<const unsigned char*>(pData);
    m_buf += "\n[DUMP] ";

    char hex[4]; // 存放 "FF " 加上 '\0'
    for (size_t i = 0; i < nSize; ++i) {
        // %02X：大写的十六进制，不足两位补零
        snprintf(hex, sizeof(hex), "%02X ", p[i]);
        m_buf += hex;

        // 排版优化：每 16 个字节换行一次，并缩进对齐，看起来不凌乱
        if ((i + 1) % 16 == 0) m_buf += "\n       ";
    }
}