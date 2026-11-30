#include <cstdio>


#include <memory.h>
#include <sys/socket.h>
#include <cerrno>

#include "Process.h"
#include "LogServer.h"



// 进程创建后执行的具体业务 - Log 相当于进程函数
int CreateLogServer(CProcess* process) {
    printf("%s(%d):<%s> pid=%d\n", __FILE__, __LINE__, __FUNCTION__, getpid());
    CLogServer logServer;
    int ret = logServer.Start();
    if (ret != 0) {
        printf("%s(%d):<%s> pid=%d errno:%d msg:%s \n", 
            __FILE__, __LINE__, __FUNCTION__, getpid(),errno,strerror(errno));
    }
    int fd = 0;
    {
        while (true) {
            ret = process->RecvFD(fd);
            if (fd == -1)break;
        }
    }
    logServer.Close();
    return 0;
}

// Client
int CreateClientServer(CProcess* process) {
    printf("%s(%d):<%s> pid=%d\n", __FILE__, __LINE__, __FUNCTION__, getpid());
    int fd = -1;
    int ret = process->RecvFD(fd);

    printf("客户端收fd\n");
    printf("%s(%d):<%s> fd=%d\n", __FILE__, __LINE__, __FUNCTION__, fd);

    if (fd != -1) {
        // 【修改】：重置文件偏移量到开头，否则会从主进程写完之后的位置开始读
        lseek(fd, 0, SEEK_SET);

        char buf[10] = "";
        read(fd, buf, sizeof(buf));
        printf("客户端读取数据\n");
        printf("%s(%d):<%s> buf=%s\n", __FILE__, __LINE__, __FUNCTION__, buf);
        close(fd);
    }
    return 0;
}

int LogTest() {
    printf("Test： 测试写入日志 %s(%d):<%s> pid=%d\n", __FILE__, __LINE__, __FUNCTION__, getpid());
    char buffer[] = "hello edoyun! 马宝国";
    usleep(1000 * 100);
    TRACEI("here is log %d %c %f %g %s 哈哈 嘻嘻 到达",10,'A',1.0f,2.0, buffer);
    //DUMPD(buffer, sizeof(buffer));
    //LOGE << 100 << " " << 'S' << " " << 0.12345f << " " << 1.23456789 << " " << buffer << "process";
    return 0;
}

int main()
{
    //CProcess::SwitchDeamon();
    // 它在栈上实例化了两个 CProcess 类的对象（实例），分别用来管理（或者说“孵化”）两个不同的子进程
    CProcess proclog, proccliets;
    // 日志进程
    printf("%s(%d):<%s> pid=%d\n", __FILE__, __LINE__, __FUNCTION__, getpid());
    proclog.SetEntryFunction(CreateLogServer, &proclog);
    int ret = proclog.CreateSubProcess(); 
    if (ret != 0) {
        printf("%s(%d):<%s> pid=%d\n", __FILE__, __LINE__, __FUNCTION__, getpid());
        return -1;
    }
    LogTest();
    // 客户端口进程
    printf("%s(%d):<%s> pid=%d\n", __FILE__, __LINE__, __FUNCTION__, getpid());
    proccliets.SetEntryFunction(CreateClientServer, &proccliets);
    ret = proccliets.CreateSubProcess();

    if (ret != 0) {
        printf("%s(%d):<%s> pid=%d\n", __FILE__, __LINE__, __FUNCTION__, getpid());
        return -1;
    }
    printf("%s(%d):<%s> pid=%d\n", __FILE__, __LINE__, __FUNCTION__, getpid());


    printf("主进程创建fd\n");
    int fd = open("./test.txt", O_RDWR | O_CREAT | O_APPEND, 0644);
    if (fd == -1) {
        printf("error: %d  msg: %s \n", errno, strerror(errno));
        return -3;
    }

    // 【修改】：主进程先写入数据
    printf("主进程向文件写入数据\n");
    write(fd, "edoyun", 6);

    printf("主进程向客户端进程发送fd\n");
    ret = proccliets.SendFD(fd);
    if (ret != 0)  printf("error: %d  msg: %s \n", errno, strerror(errno));

    printf("%s(%d):<%s> ret=%d\n", __FILE__, __LINE__, __FUNCTION__, ret);
    close(fd);

    proclog.SendFD(-1);
    printf("%s 向你问好!\n", "EPlayerServer");
    return 0;
}