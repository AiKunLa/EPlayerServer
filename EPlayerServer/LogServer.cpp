#include "LogServer.h"
#include <sys/stat.h>  // 用于 mkdir
#include <chrono>      // 用于获取高精度时间
#include <cstdio>      // 用于 snprintf, fwrite
#include <ctime>       // 用于 localtime_r
#include <cstdarg>
#include <errno.h>     // 用于 errno 判断
#include <fcntl.h>     // 用于 fcntl

// ==========================================
// 定义统一的调试输出宏
// ==========================================
// 格式：[日志组件] 文件名(行号):<函数名> [TID:0x线程ID] 日志内容
#define LOG_DEBUG_LOG(fmt, ...) \
    printf("[日志组件] %s(%d):<%s> [TID:0x%lx] " fmt "\n", \
           __FILE__, __LINE__, __FUNCTION__, (unsigned long)pthread_self(), ##__VA_ARGS__)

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
    LOG_DEBUG_LOG("正在初始化日志服务...");

    // 防止重复启动
    if (m_server != NULL) {
        LOG_DEBUG_LOG("失败：服务已经启动，无需重复启动。");
        return -1;
    }

    // 检查 log 目录是否存在（W_OK 可写，R_OK 可读），不存在则创建
    if (access("log", W_OK | R_OK) != 0) {
        LOG_DEBUG_LOG("警告：log 目录不存在或权限不足，尝试创建...");
        mkdir("log", 0755);
    }

    // "w+" 模式：读写打开，若文件存在则清空内容，不存在则创建
    m_file = fopen(m_path.c_str(), "w+");
    if (!m_file) {
        LOG_DEBUG_LOG("失败：无法打开日志文件！路径: %s", m_path.c_str());
        return -2; // 文件打开失败
    }
    LOG_DEBUG_LOG("成功：日志文件已打开，路径: %s", m_path.c_str());

    // 创建 Epoll 实例，参数 1 表示监听的最大事件数
    int ret = m_epoll.Create(1);
    if (ret != 0) {
        LOG_DEBUG_LOG("失败：Epoll 创建失败！错误码: %d", ret);
        return -2;
    }
    LOG_DEBUG_LOG("成功：Epoll 实例已创建。");

    // 创建本地 Unix Domain Socket 服务端
    m_server = new CLocalSocket();
    if (m_server == NULL) {
        LOG_DEBUG_LOG("失败：Socket 对象分配内存失败！");
        Close();
        return -3;
    }

    // 初始化服务端 Socket，绑定到指定的本地路径 "./log/server.sock"
    ret = m_server->Init(CSockParam("./log/server.sock", (int)SOCK_ISSERVER));
    if (ret != 0) {
        LOG_DEBUG_LOG("失败：Socket 初始化(Bind/Listen)失败！错误码: %d", ret);
        Close();
        return -4;
    }
    LOG_DEBUG_LOG("成功：本地 Socket 已初始化，监听路径: ./log/server.sock");

    // 【关键修复步骤】将监听 Socket 加入 Epoll 监听
    ret = m_epoll.Add(*m_server, EpollData((void*)m_server), EPOLLIN | EPOLLERR);
    if (ret != 0) {
        LOG_DEBUG_LOG("失败：监听 Socket 加入 Epoll 失败！错误码: %d", ret);
        Close();
        return -5;
    }
    LOG_DEBUG_LOG("成功：监听 Socket 已加入 Epoll 事件监听。");

    // 启动后台线程，开始执行 ThreadFunc
    ret = m_thread.Start();
    if (ret != 0) {
        LOG_DEBUG_LOG("失败：后台线程启动失败！错误码: %d", ret);
        Close();
        return -6;
    }
    LOG_DEBUG_LOG("成功：后台接收线程已拉起。");
    LOG_DEBUG_LOG("================= 启动完成 =================");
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

    LOG_DEBUG_LOG("后台日志接收线程已启动，开始监听...");

    // 只要线程句柄有效、Epoll 有效、服务端 Socket 有效，就持续监听
    while (m_thread.isValid() && (m_epoll != -1) && (m_server != NULL)) {
        // 阻塞等待事件发生，超时时间 1 秒（用于定期检查循环条件）
        size_t ret = m_epoll.WaitEvents(events, 1);

        if (ret < 0) {
            LOG_DEBUG_LOG("Epoll 发生严重错误，退出监听线程！错误码: %zd", ret);
            break;
        }

        if (ret > 0) {
            // LOG_DEBUG_LOG("触发事件数: %zu", ret); // 如果刷屏太严重，这行可以注释掉

            // 遍历本次触发的所有事件
            for (size_t i = 0; i < ret; i++) {
                if (events[i].events & EPOLLERR) {
                    LOG_DEBUG_LOG("警告：检测到 EPOLLERR 事件，跳过当前事件处理。");
                    break;
                }

                // 【场景一：服务端监听 Socket 触发】说明有新的业务线程连接进来了
                if (events[i].data.ptr == m_server) {
                    CSocketBase* pClient = NULL;
                    int linkRet = m_server->Link(&pClient);
                    if (linkRet < 0) {
                        LOG_DEBUG_LOG("接收新连接失败，错误码: %d", linkRet);
                        continue;
                    }

                    LOG_DEBUG_LOG("有新的业务线程(客户端)连入! 客户端句柄: %p", (void*)pClient);
                    mapClients[*pClient] = pClient;

                    // 将新客户端的 Socket 注册进 Epoll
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
                            // LOG_DEBUG_LOG("收到日志数据, 大小: %d 字节.", r); // 数据接收频繁时可注释
                            WriteLog(data);
                        }
                        else if (r == 0) {
                            // r == 0 表示对端（客户端）正常关闭了连接
                            LOG_DEBUG_LOG("客户端正常断开连接 (r=0)。句柄: %p", (void*)pClient);
                            mapClients[*pClient] = NULL;
                            delete pClient;
                        }
                        else { // r < 0
                            // ⚠️ 判断 errno：如果是非阻塞 IO 没数据，不能断开连接！
                            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                                continue;
                            }
                            LOG_DEBUG_LOG("客户端发生网络错误! 句柄: %p, 返回: %d, errno: %d", (void*)pClient, r, errno);
                            mapClients[*pClient] = NULL;
                            delete pClient;
                        }
                    }
                }
            }
        }
    }

    LOG_DEBUG_LOG("监听线程即将退出，正在清理剩余客户端...");
    for (auto& pair : mapClients) {
        if (pair.second) {
            LOG_DEBUG_LOG("清理残留客户端句柄: %p", (void*)pair.second);
            delete pair.second;
        }
    }

    LOG_DEBUG_LOG("后台日志接收线程已安全退出。");
    return 0;
}

/**
 * 关闭服务，释放所有底层资源
 */
int CLogServer::Close() {
    LOG_DEBUG_LOG("正在关闭服务并释放资源...");

    if (m_server != NULL) {
        CSocketBase* p = m_server;
        m_server = NULL;
        delete p;
    }

    m_epoll.Close();
    m_thread.Stop();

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
    // static thread_local：每个线程独立 Socket，无锁并发
    static thread_local CLocalSocket client;
    static thread_local bool init = false;

    if (!init) {
        LOG_DEBUG_LOG("线程尝试连接日志服务端...");
        int ret = client.Init(CSockParam("./log/server.sock", 0));

        if (ret != 0) {
            LOG_DEBUG_LOG("连接失败! 错误码: %d", ret);
            return; // 静默失败，绝不影响主业务
        }
        client.Link();
        init = true;
        LOG_DEBUG_LOG("线程连接服务端成功!");
    }

    const Buffer& buf = info;

    // 【调试输出】打印准备发送的完整日志内容
    LOG_DEBUG_LOG("准备发送日志 (%zu 字节):\n%s", buf.size(), buf.c_str());

    int sendRet = client.Send(info);

    // 【调试输出】发送结果
    LOG_DEBUG_LOG("发送结果: %d", sendRet);
}

/**
 * 获取当前时间字符串，精确到毫秒
 * 返回格式：2023-10-01_12-00-00_123
 */
Buffer CLogServer::GetTimeStr() {
    char buf[64];
    auto now = std::chrono::system_clock::now();
    auto time_t_now = std::chrono::system_clock::to_time_t(now);
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()) % 1000;

    struct tm tm_now;
    localtime_r(&time_t_now, &tm_now);

    snprintf(buf, sizeof(buf), "%04d-%02d-%02d_%02d-%02d-%02d_%03d",
        tm_now.tm_year + 1900, tm_now.tm_mon + 1, tm_now.tm_mday,
        tm_now.tm_hour, tm_now.tm_min, tm_now.tm_sec, (int)ms.count());

    return Buffer(buf);
}

/**
 * 将日志字符串写入本地文件
 */
int CLogServer::WriteLog(const Buffer& data) {
    if (m_file != NULL) {
        fwrite(data.c_str(), 1, data.size(), m_file);
        fflush(m_file); // 强制刷新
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
        int size = vsnprintf(nullptr, 0, fmt, args);
        va_end(args);

        if (size > 0) {
            std::vector<char> buf(size + 1);
            va_start(args, fmt);
            vsnprintf(buf.data(), buf.size(), fmt, args);
            va_end(args);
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
 */
LogInfo::~LogInfo() {
    if (bAuto && !m_buf.empty()) {
        CLogServer::Trace(*this);
    }
}

/**
 * 格式化日志头：文件(行号):[级别][时间戳]<进程ID-线程ID>(函数名)
 */
void LogInfo::FormatHeader(const char* file, int line, const char* func, pid_t pid, pthread_t tid, int level) {
    const char* sLevel[] = { "INFO", "DEBUG", "WARNING", "ERROR", "FATAL" };
    const char* lv = (level >= 0 && level < 5) ? sLevel[level] : "UNKNOWN";

    m_buf = file;
    m_buf += "(" + std::to_string(line) + "):[" + lv + "][" + CLogServer::GetTimeStr() + "]<";
    m_buf += std::to_string(pid) + "-" + std::to_string((unsigned long)tid) + ">(" + func + ") ";
}

/**
 * 追加十六进制内存数据格式化
 */
void LogInfo::AppendHex(const void* pData, size_t nSize) {
    const unsigned char* p = static_cast<const unsigned char*>(pData);
    m_buf += "\n[DUMP] ";

    char hex[4];
    for (size_t i = 0; i < nSize; ++i) {
        snprintf(hex, sizeof(hex), "%02X ", p[i]);
        m_buf += hex;

        if ((i + 1) % 16 == 0) m_buf += "\n       ";
    }
}