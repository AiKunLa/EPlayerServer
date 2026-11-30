#pragma once
#include <memory.h>
#include <fcntl.h>

#include <sys/socket.h>

#include <sys/uio.h>
#include <stdlib.h>
#include <cerrno>

#include <sys/stat.h>
#include <signal.h>

#include "CFunction.h"

// CProcess 是进程对象、 管理进程的生命周期，并持有CFunctionBase指针，CFunctionBase则是进程回调函数接口，继承了这个类的派生类会实现进程回调函数，
class CProcess {
public:
    CProcess() {
        m_func = NULL;
        memset(pipes, 0, sizeof(pipes));
    }

    ~CProcess() {
        if (m_func != NULL) {
            delete m_func;
            m_func = NULL;
        }
    }

    // 执行函数和参数的绑定
    template<typename _FUNCTION_, typename... _ARGS_>
    int SetEntryFunction(_FUNCTION_ func, _ARGS_... args) {
        m_func = new CFunction<_FUNCTION_, _ARGS_...>(func, args...);
        return 0;
    }

    // 创建进程
    int CreateSubProcess() {
        if (m_func == NULL) return -1;
        int ret = socketpair(AF_LOCAL, SOCK_STREAM, 0, pipes);
        if (ret == -1) return -2;

        pid_t pid = fork(); // 在父进程中返回子进程id，子进程中返回0，返回-1代表错误
        if (pid == -1) return -2;
        if (pid == 0) {
            close(pipes[1]);
            pipes[1] = 0;
            ret = (*m_func)();
            /*
fork() 出的子进程在执行完业务后，绝对不能 return，否则它会回到 main 函数里继续往下执行！这就是为什么截图中会出现多个混乱的 PID，父进程和子进程都在疯狂互相 fork。
解决办法：必须使用 exit(ret); 或 _exit(ret);。
            */
            exit(ret);
        }
        // 主进程
        close(pipes[0]);
        pipes[0] = 0;
        m_pid = pid;
        return 0;
    }

    /**
     * @brief 将文件描述符 fd 发送到另一个进程
     * @param fd 需要传递的文件描述符
     * @return 成功返回发送的字节数，失败返回 -1
     */
    int SendFD(int fd) {
        // 1. 定义消息头结构体 msghdr
        struct msghdr msg = { 0 }; // 建议初始化为0，防止随机垃圾数据
        // 2. 定义 I/O 向量数组 iovec，用于存放普通数据（非控制数据）
        iovec iov[2];

        // 设置第 1 段普通数据："edoyun"，长度为 7 字节
        iov[0].iov_base = (char*)"edoyun";
        iov[0].iov_len = 7;

        // 设置第 2 段普通数据："jueding"，长度为 8 字节
        iov[1].iov_base = (char*)"jueding";
        iov[1].iov_len = 8;

        // 将 I/O 向量挂载到消息头上
        msg.msg_iov = iov;
        msg.msg_iovlen = 2; // I/O 向量数组的元素个数

        // 3. 分配控制消息缓冲区
        // CMSG_LEN 宏用于计算存储一个控制消息（包含头部和数据部分）所需的总字节数
        // 这里我们需要传递一个 int 类型的文件描述符，所以 sizeof(int)
        cmsghdr* cmsg = (cmsghdr*)calloc(1, CMSG_LEN(sizeof(int)));
        if (cmsg == NULL) return -1;

        // 4. 填充控制消息（cmsghdr）的头部信息
        cmsg->cmsg_len = CMSG_LEN(sizeof(int)); // 控制消息的总长度
        cmsg->cmsg_level = SOL_SOCKET;          // 级别：套接字层
        cmsg->cmsg_type = SCM_RIGHTS;           // 类型：SCM_RIGHTS 表示传递文件描述符访问权限

        // 5. 将文件描述符填入控制消息的数据部分
        // CMSG_DATA 宏用于获取控制消息中实际数据区域的指针
        *(int*)CMSG_DATA(cmsg) = fd;

        // 6. 将控制消息挂载到消息头 msg 上
        msg.msg_control = cmsg;
        msg.msg_controllen = cmsg->cmsg_len;

        // 7. 调用 sendmsg 发送整个消息（包含普通数据 + 控制数据）
        // 注意：pipes[1] 必须是一个 Unix 域套接字（如 socketpair 创建的），
        // 普通管道（pipe）是不支持传递文件描述符的。
        ssize_t ret = sendmsg(pipes[1], &msg, 0);

        if (ret == -1) {
            free(cmsg);
            return -2;
        }
        free(cmsg);
        return 0;
    }

    int RecvFD(int& fd) {
        msghdr msg = { 0 }; // 建议初始化，防止野指针
        iovec iov[2];
        char buf[][10] = { "", "" }; // 准备两块 10 字节的缓冲区，用来接收普通数据

        // 1. 挂载普通数据缓冲区
        iov[0].iov_base = buf[0];
        iov[0].iov_len = sizeof(buf[0]);
        iov[1].iov_base = buf[1];
        iov[1].iov_len = sizeof(buf[1]);
        msg.msg_iov = iov;
        msg.msg_iovlen = 2;

        // 2. 准备控制消息（Control Message）的缓冲区
        cmsghdr* cmsg = (cmsghdr*)calloc(1, CMSG_LEN(sizeof(int)));
        cmsg->cmsg_len = CMSG_LEN(sizeof(int)); // 长度
        cmsg->cmsg_level = SOL_SOCKET;          // 级别：套接字
        cmsg->cmsg_type = SCM_RIGHTS;           // 类型：传递权限（文件描述符）

        // 3. 将控制消息挂载到 msg 结构体上
        msg.msg_control = cmsg;
        msg.msg_controllen = CMSG_LEN(sizeof(int));

        // 4. 阻塞等待接收数据（红色笔迹重点标记的地方）
        // pipes[0] 是 Unix 域套接字的读端
        ssize_t ret = recvmsg(pipes[0], &msg, 0);
        if (ret == -1) {
            free(cmsg);
            return -2;
        }
        // ---------------------------------------------------------
        // 到这里，发送端的 fd 已经被内核放到了 cmsg 的数据区里。
        // 你必须把它提取出来才能用：
        int recv_fd = *(int*)CMSG_DATA(cmsg);
        fd = recv_fd;
        // ---------------------------------------------------------

        // 使用完后，记得释放内存
        free(cmsg);

        return 0; // 实际应该返回 recv_fd

    }

    static int SwitchDeamon() {
        // 1. fork 并让父进程退出，脱离终端控制
        pid_t pid = fork();
        if (pid < 0) return -1;
        if (pid > 0) exit(0); // 父进程直接退出

        // 2. 创建新会话，成为会话组长，彻底脱离控制终端
        if (setsid() < 0) return -1;

        // 3. 再次 fork，防止进程重新获得控制终端 (System V 标准要求)
        pid = fork();
        if (pid < 0) return -1;
        if (pid > 0) exit(0); // 第一个子进程退出

        // 4. 改变当前工作目录，防止占用运行目录导致无法卸载
        // 这里如果没有特殊需求，可以改为你项目的绝对路径，或者保留 chdir("/")
        // chdir("/"); 

        // 5. 重置文件权限掩码
        umask(0);

        // 6. 处理子进程退出信号，防止僵尸进程
        signal(SIGCHLD, SIG_IGN);

        // 忽略挂起信号
        signal(SIGHUP, SIG_IGN);

        // 7. 核心：重定向标准输入输出到 /dev/null
        // 绝对不要直接 close(1)，而是用 dup2 重定向
        int fd = open("/dev/null", O_RDWR);
        if (fd != -1) {
            dup2(fd, STDIN_FILENO);  // 重定向 0
            dup2(fd, STDOUT_FILENO); // 重定向 1
            dup2(fd, STDERR_FILENO); // 重定向 2
            if (fd > STDERR_FILENO) {
                close(fd); // 如果 fd 不是 0,1,2，则关闭多余的
            }
        }

        return 0;
    }

private:
    pid_t m_pid;
    CFunctionBase* m_func;
    int pipes[2]; // 通信管道
};
