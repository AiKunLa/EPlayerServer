#include <cstdio>


#include <memory.h>
#include <sys/socket.h>
#include <cerrno>

//#include "Process.h"
//#include "LogServer.h"
//#include "ThreadPool.h"
#include "EdoyunPlayerServer.h"

#include "HttpParser.h"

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

int oldTest() {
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
    // 客户端口进程
    printf("%s(%d):<%s> pid=%d\n", __FILE__, __LINE__, __FUNCTION__, getpid());
    proccliets.SetEntryFunction(CreateClientServer, &proccliets);
    ret = proccliets.CreateSubProcess();

    //日志测试
    LogTest();


    // 进程之间通信测试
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



    CThreadPool pool;
    ret = pool.Start(4);
    printf("%s(%d):<%s> ret=%d\n", __FILE__, __LINE__, __FUNCTION__, ret);
    if (ret != 0) printf("errno:%d msg %s \n", errno, strerror(errno));

    ret = pool.AddTask(LogTest);
    printf("%s(%d):<%s> ret=%d\n", __FILE__, __LINE__, __FUNCTION__, ret);

    ret = pool.AddTask(LogTest);
    printf("%s(%d):<%s> ret=%d\n", __FILE__, __LINE__, __FUNCTION__, ret);

    ret = pool.AddTask(LogTest);
    printf("%s(%d):<%s> ret=%d\n", __FILE__, __LINE__, __FUNCTION__, ret);

    ret = pool.AddTask(LogTest);
    printf("%s(%d):<%s> ret=%d\n", __FILE__, __LINE__, __FUNCTION__, ret);

    (void)getchar();
    pool.Close();

    // 结束日志进程
    proclog.SendFD(-1);
    (void)getchar();
    printf("%s 向你问好!\n", "EPlayerServer");

    return 0;
}


int Main() {
    int ret = 0;
    CProcess proclog;
    ret = proclog.SetEntryFunction(CreateLogServer, &proclog);

    ret = proclog.CreateSubProcess();

    CEdoyunPlayerServer business(2);
    CServer server;
    ret = server.Init(&business);
    ret = server.Run();
    return 0;
}


int httpTest() {
    Buffer str = "GET /favicon.ico HTTP/1.1\r\n"
        "Host: 0.0.0.0=5000\r\n"
        "User-Agent: Mozilla/5.0 (X11; U; Linux i686; en-US; rv:1.9) Gecko/2008061015 Firefox/3.0\r\n"
        "Accept: text/html,application/xhtml+xml,application/xml;q=0.9,*/*; q = 0.8\r\n"
        "Accept-Language: en-us,en;q=0.5\r\n"
        "Accept-Encoding: gzip,deflate\r\n"
        "Accept-Charset: ISO-8859-1,utf-8;q=0.7,*;q=0.7\r\n"
        "Keep-Alive: 300\r\n"
        "Connection: keep-alive\r\n"
        "\r\n";
    CHttpParser parser;
    size_t size = parser.Parser(str);

    if (parser.Errno() != 0) {
        printf("errno %d\n", parser.Errno());
        return -1;
    }
    if (size != 368) {
        printf("size error:%lld\n", size);
        return -2;
    }
    printf("method %d url %s\n", parser.Method(), parser.Url());
    str = "GET /favicon.ico HTTP/1.1\r\n"
        "Host: 0.0.0.0=5000\r\n"
        "User-Agent: Mozilla/5.0 (X11; U; Linux i686; en-US; rv:1.9) Gecko/2008061015 Firefox/3.0\r\n"
        "Accept: text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8\r\n";;
    size = parser.Parser(str);

    //printf("errno %d size %lld\n", size,);



    UrlParser urlParser1("https://www.baidu.com/s?ie=utf8&oe=utf8&wd=httplib&tn=98010089_dg&ch=3");
    int ret = urlParser1.Parser();
    if (ret != 0) {
        printf("urlParser1 faild:%d\n", ret);
        return -6;
    }

    printf("ie = %s except:utf8\n", (char*)urlParser1["ie"]);
    printf("oe = %s except:utf8\n", (char*)urlParser1["oe"]);
    printf("wd = %s except:httplib\n", (char*)urlParser1["wd"]);
    printf("tn = %s except:98010089_dg\n", (char*)urlParser1["tn"]);
    printf("ch = %s except:3\n", (char*)urlParser1["ch"]);

    UrlParser urlParser2("http://127.0.0.1:19811/?time=144000&salt=9527&user=test&sign=1234567890abcdef");
    ret = urlParser2.Parser();

    if (ret != 0) {
        printf("urlParser1 faild:%d\n", ret);
        return -6;
    }
    printf("time = %s except:144000\n", (char*)urlParser2["time"]);
    printf("salt = %s except:9527\n", (char*)urlParser2["salt"]);
    printf("user = %s except:test\n", (char*)urlParser2["user"]);
    printf("sign = %s except:1234567890abcdef\n", (char*)urlParser2["sign"]);

    return 0;
}
    

 
int main()
{
    httpTest();
}