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

// ==========================================
// 定义进程管理模块的调试输出宏
// ==========================================
#include <stdio.h>
#include <unistd.h>
#define PROC_LOG(fmt, ...) \
    printf("[进程管理] %s(%d):<%s> [PID:%d] " fmt "\n", \
           __FILE__, __LINE__, __FUNCTION__, getpid(), ##__VA_ARGS__)

// CProcess 是进程对象、 管理进程的生命周期，并持有CFunctionBase指针，CFunctionBase则是进程回调函数接口，继承了这个类的派生类会实现进程回调函数，
class CProcess {
public:
    CProcess() {
        m_func = NULL;
        memset(pipes, 0, sizeof(pipes));
        PROC_LOG("CProcess 对象已创建。");
    }

    ~CProcess() {
        if (m_func != NULL) {
            delete m_func;
            m_func = NULL;
        }
        PROC_LOG("CProcess 对象已析构，已清理资源。");
    }

    // 执行函数和参数的绑定
    template<typename _FUNCTION_, typename... _ARGS_>
    int SetEntryFunction(_FUNCTION_ func, _ARGS_... args) {
        m_func = new CFunction<_FUNCTION_, _ARGS_...>(func, args...);
        PROC_LOG("成功设置子进程的入口函数。");
        return 0;
    }

    // 创建进程
    int CreateSubProcess() {
        if (m_func == NULL) {
            PROC_LOG("错误：未设置入口函数，无法创建子进程！");
            return -1;
        }

        int ret = socketpair(AF_LOCAL, SOCK_STREAM, 0, pipes);
        if (ret == -1) {
            PROC_LOG("错误：socketpair 创建失败，errno: %d", errno);
            return -2;
        }
        PROC_LOG("socketpair 创建成功，pipes[0]=%d, pipes[1]=%d", pipes[0], pipes[1]);

        pid_t pid = fork();
        if (pid == -1) {
            PROC_LOG("错误：fork() 失败，errno: %d", errno);
            return -2;
        }

        if (pid == 0) {
            // 子进程逻辑
            PROC_LOG("【子进程】已启动 (PID: %d)。关闭读端 pipes[0]...", getpid());
            close(pipes[1]);
            pipes[1] = 0;

            PROC_LOG("【子进程】开始执行入口函数...");
            ret = (*m_func)();
            PROC_LOG("【子进程】入口函数执行完毕，返回值: %d，准备退出。", ret);

            // ⚠️ 千万不要用 return 或 exit(0) 之外的退出方式，否则会回到 main
            exit(ret);
        }

        // 主进程逻辑
        close(pipes[0]);
        pipes[0] = 0;
        m_pid = pid;
        PROC_LOG("【父进程】成功创建子进程，子进程 PID: %d。已关闭读端 pipes[0]。", m_pid);
        return 0;
    }

    /**
     * @brief 将文件描述符 fd 发送到另一个进程
     * @param fd 需要传递的文件描述符
     * @return 成功返回发送的字节数，失败返回 -1
     */
    int SendFD(int fd) {
        PROC_LOG("准备通过 Socket 发送文件描述符: %d", fd);

        struct msghdr msg = { 0 };
        iovec iov[2];

        iov[0].iov_base = (char*)"edoyun";
        iov[0].iov_len = 7;
        iov[1].iov_base = (char*)"jueding";
        iov[1].iov_len = 8;

        msg.msg_iov = iov;
        msg.msg_iovlen = 2;

        cmsghdr* cmsg = (cmsghdr*)calloc(1, CMSG_LEN(sizeof(int)));
        if (cmsg == NULL) {
            PROC_LOG("错误：calloc 分配控制消息内存失败！");
            return -1;
        }

        cmsg->cmsg_len = CMSG_LEN(sizeof(int));
        cmsg->cmsg_level = SOL_SOCKET;
        cmsg->cmsg_type = SCM_RIGHTS;

        *(int*)CMSG_DATA(cmsg) = fd;

        msg.msg_control = cmsg;
        msg.msg_controllen = cmsg->cmsg_len;

        ssize_t ret = sendmsg(pipes[1], &msg, 0);

        if (ret == -1) {
            PROC_LOG("错误：sendmsg 发送 fd 失败，errno: %d", errno);
            free(cmsg);
            return -2;
        }

        PROC_LOG("发送文件描述符成功！发送字节数: %zd", ret);
        free(cmsg);
        return 0;
    }

    int SendSocket(int fd, const sockaddr_in* addin) {
        PROC_LOG("准备通过 Socket 发送文件描述符: %d", fd);

        struct msghdr msg = { 0 };
        iovec iov[2];

        iov[0].iov_base = (void*)addin;
        iov[0].iov_len = sizeof(addin);
        iov[1].iov_base = (char*)"jueding";
        iov[1].iov_len = 8;

        msg.msg_iov = iov;
        msg.msg_iovlen = 2;

        cmsghdr* cmsg = (cmsghdr*)calloc(1, CMSG_LEN(sizeof(int)));
        if (cmsg == NULL) {
            PROC_LOG("错误：calloc 分配控制消息内存失败！");
            return -1;
        }

        cmsg->cmsg_len = CMSG_LEN(sizeof(int));
        cmsg->cmsg_level = SOL_SOCKET;
        cmsg->cmsg_type = SCM_RIGHTS;

        *(int*)CMSG_DATA(cmsg) = fd;

        msg.msg_control = cmsg;
        msg.msg_controllen = cmsg->cmsg_len;

        ssize_t ret = sendmsg(pipes[1], &msg, 0);

        if (ret == -1) {
            PROC_LOG("错误：sendmsg 发送 fd 失败，errno: %d", errno);
            free(cmsg);
            return -2;
        }

        PROC_LOG("发送文件描述符成功！发送字节数: %zd", ret);
        free(cmsg);
        return 0;
    }


    int RecvFD(int& fd) {
        PROC_LOG("准备接收文件描述符...");

        msghdr msg = { 0 };
        iovec iov[2];
        char buf[][10] = { "", "" };

        iov[0].iov_base = buf[0];
        iov[0].iov_len = sizeof(buf[0]);
        iov[1].iov_base = buf[1];
        iov[1].iov_len = sizeof(buf[1]);
        msg.msg_iov = iov;
        msg.msg_iovlen = 2;

        cmsghdr* cmsg = (cmsghdr*)calloc(1, CMSG_LEN(sizeof(int)));
        if (cmsg == NULL) {
            PROC_LOG("错误：calloc 分配控制消息内存失败！");
            return -1;
        }
        cmsg->cmsg_len = CMSG_LEN(sizeof(int));
        cmsg->cmsg_level = SOL_SOCKET;
        cmsg->cmsg_type = SCM_RIGHTS;

        msg.msg_control = cmsg;
        msg.msg_controllen = CMSG_LEN(sizeof(int));

        // 阻塞等待接收数据
        ssize_t ret = recvmsg(pipes[0], &msg, 0);
        if (ret == -1) {
            PROC_LOG("错误：recvmsg 接收 fd 失败，errno: %d", errno);
            free(cmsg);
            fd = -1;
            return -3;
        }

        // 提取 fd， CMSG_DATA 无法处理传过来的是-1
        cmsghdr* hdr = CMSG_FIRSTHDR(&msg);
        if (hdr == NULL || hdr->cmsg_level != SOL_SOCKET ||
            hdr->cmsg_type != SCM_RIGHTS ||
            msg.msg_controllen < CMSG_LEN(sizeof(int))) {
            free(cmsg);
            fd = -1;
            return -4;               // 普通消息，没有 fd
        }
        fd = *(int*)CMSG_DATA(hdr);

        PROC_LOG("接收文件描述符成功！提取到的 fd: %d, 接收数据字节数: %zd", fd, ret);

        free(cmsg);
        return 0;
    }

    int RecvSocket(int& fd, sockaddr_in* addin) {
        PROC_LOG("准备接收文件描述符...");

        msghdr msg = { 0 };
        iovec iov[2];
        char buf[][10] = { "", "" };

        iov[0].iov_base = addin;
        iov[0].iov_len = sizeof(sockaddr_in);
        iov[1].iov_base = buf[1];
        iov[1].iov_len = sizeof(buf[1]);
        msg.msg_iov = iov;
        msg.msg_iovlen = 2;

        cmsghdr* cmsg = (cmsghdr*)calloc(1, CMSG_LEN(sizeof(int)));
        if (cmsg == NULL) {
            PROC_LOG("错误：calloc 分配控制消息内存失败！");
            return -1;
        }
        cmsg->cmsg_len = CMSG_LEN(sizeof(int));
        cmsg->cmsg_level = SOL_SOCKET;
        cmsg->cmsg_type = SCM_RIGHTS;

        msg.msg_control = cmsg;
        msg.msg_controllen = CMSG_LEN(sizeof(int));

        // 阻塞等待接收数据
        ssize_t ret = recvmsg(pipes[0], &msg, 0);
        if (ret == -1) {
            PROC_LOG("错误：recvmsg 接收 fd 失败，errno: %d", errno);
            free(cmsg);
            fd = -1;
            return -3;
        }

        // 提取 fd， CMSG_DATA 无法处理传过来的是-1
        cmsghdr* hdr = CMSG_FIRSTHDR(&msg);
        if (hdr == NULL || hdr->cmsg_level != SOL_SOCKET ||
            hdr->cmsg_type != SCM_RIGHTS ||
            msg.msg_controllen < CMSG_LEN(sizeof(int))) {
            free(cmsg);
            fd = -1;
            return -4;               // 普通消息，没有 fd
        }
        fd = *(int*)CMSG_DATA(hdr);

        PROC_LOG("接收文件描述符成功！提取到的 fd: %d, 接收数据字节数: %zd", fd, ret);

        free(cmsg);
        return 0;
    }


    static int SwitchDeamon() {
        PROC_LOG("【守护进程】准备将当前进程转入后台 (Daemon)...");

        // 1. fork 并让父进程退出
        pid_t pid = fork();
        if (pid < 0) {
            PROC_LOG("【守护进程】错误：第一次 fork 失败！errno: %d", errno);
            return -1;
        }
        if (pid > 0) {
            PROC_LOG("【守护进程】父进程 (PID: %d) 准备退出，交由子进程 (PID: %d) 继续。", getpid(), pid);
            exit(0);
        }

        // 2. 创建新会话
        if (setsid() < 0) {
            PROC_LOG("【守护进程】错误：setsid 失败！errno: %d", errno);
            return -1;
        }
        PROC_LOG("【守护进程】setsid 成功，已成为会话组长。");

        // 3. 再次 fork，防止重新获得控制终端
        pid = fork();
        if (pid < 0) {
            PROC_LOG("【守护进程】错误：第二次 fork 失败！errno: %d", errno);
            return -1;
        }
        if (pid > 0) {
            PROC_LOG("【守护进程】第一个子进程 (PID: %d) 退出，交由孙进程 (PID: %d) 继续。", getpid(), pid);
            exit(0);
        }

        // 4. 改变当前工作目录
        // chdir("/"); 

        // 5. 重置文件权限掩码
        umask(0);

        // 6. 处理信号
        signal(SIGCHLD, SIG_IGN);
        signal(SIGHUP, SIG_IGN);

        // 7. 重定向标准输入输出
        int fd = open("/dev/null", O_RDWR);
        if (fd != -1) {
            // ⚠️【极度重要警告】⚠️
            // dup2 之后，标准输出就变成 /dev/null 了！
            // 下面这行打印你【绝对】看不到（因为它执行完后，printf 就被重定向到黑洞了）。
            // 如果想在守护进程中看日志，必须用文件 I/O (fopen, fwrite) 自己写日志文件。
            PROC_LOG("【守护进程】正在重定向标准输入/输出到 /dev/null。之后的控制台打印将失效！");

            dup2(fd, STDIN_FILENO);
            dup2(fd, STDOUT_FILENO);
            dup2(fd, STDERR_FILENO);
            if (fd > STDERR_FILENO) {
                close(fd);
            }
        }

        return 0;
    }

private:
    pid_t m_pid;
    CFunctionBase* m_func;
    int pipes[2];
};