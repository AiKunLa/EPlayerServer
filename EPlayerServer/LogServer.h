#pragma once

/* =========================================================================
 * 文件说明：轻量级异步日志组件（头文件）
 * ========================================================================= */

#include "Thread.h"
#include "Epoll.h"
#include "Sokcet.h"
#include <sstream>
#include <vector>
#include <string>
#include <sys/types.h> // 提供 pid_t
#include <unistd.h>    // 提供 getpid
#include <pthread.h>   // 提供 pthread_t 和 pthread_self

 // 前置声明
class LogInfo;

// 日志级别枚举
enum LogLevel {
    LOG_INFO,
    LOG_DEBUG,
    LOG_WARNING,
    LOG_ERROR,
    LOG_FATAL
};

// =========================================================================
// CLogServer 类声明
// =========================================================================
class CLogServer {
public:
    CLogServer();
    ~CLogServer();

    // 禁止拷贝
    CLogServer(const CLogServer&) = delete;
    CLogServer& operator=(const CLogServer&) = delete;

public:
    int Start();
    int ThreadFunc();
    int Close();

    // 核心接口
    static void Trace(const LogInfo& info);
    static Buffer GetTimeStr();

private:
    int WriteLog(const Buffer& data);

private:
    CThread m_thread;
    CEpoll m_epoll;
    CSocketBase* m_server;
    Buffer m_path;
    FILE* m_file;
};

// =========================================================================
// LogInfo 类声明
// =========================================================================
class LogInfo {
public:
    // 构造函数声明
    LogInfo(const char* file, int line, const char* func, pid_t pid, pthread_t tid, int level, const char* fmt, ...);
    LogInfo(const char* file, int line, const char* func, pid_t pid, pthread_t tid, int level);
    LogInfo(const char* file, int line, const char* func, pid_t pid, pthread_t tid, int level, void* pData, size_t nSize);

    // 析构函数声明
    ~LogInfo();

    // 隐式类型转换：保持内联（极短）
    operator const Buffer& () const { return m_buf; }

    // 【注意】模板函数必须在头文件中实现，否则链接器找不到
    template<typename T>
    LogInfo& operator<<(const T& data) {
        m_oss << data;
        return *this;
    }

    // 字符串特化实现（极短，保持内联）
    LogInfo& operator<<(const std::string& data) { m_buf += data; return *this; }
    LogInfo& operator<<(const char* data) { m_buf += data; return *this; }

private:
    // 私有辅助函数声明
    void FormatHeader(const char* file, int line, const char* func, pid_t pid, pthread_t tid, int level);
    void AppendHex(const void* pData, size_t nSize);

private:
    bool bAuto;
    Buffer m_buf;
    std::ostringstream m_oss;
};

// =========================================================================
// 日志宏定义（必须留在头文件中供业务代码使用）
// =========================================================================
#ifndef TRACE
#define TRACEI(...) CLogServer::Trace(LogInfo(__FILE__, __LINE__, __FUNCTION__, getpid(), pthread_self(), LOG_INFO, __VA_ARGS__))
#define TRACED(...) CLogServer::Trace(LogInfo(__FILE__, __LINE__, __FUNCTION__, getpid(), pthread_self(), LOG_DEBUG, __VA_ARGS__))
#define TRACEW(...) CLogServer::Trace(LogInfo(__FILE__, __LINE__, __FUNCTION__, getpid(), pthread_self(), LOG_WARNING, __VA_ARGS__))
#define TRACEE(...) CLogServer::Trace(LogInfo(__FILE__, __LINE__, __FUNCTION__, getpid(), pthread_self(), LOG_ERROR, __VA_ARGS__))
#define TRACEF(...) CLogServer::Trace(LogInfo(__FILE__, __LINE__, __FUNCTION__, getpid(), pthread_self(), LOG_FATAL, __VA_ARGS__))

#define LOGI LogInfo(__FILE__, __LINE__, __FUNCTION__, getpid(), pthread_self(), LOG_INFO)
#define LOGD LogInfo(__FILE__, __LINE__, __FUNCTION__, getpid(), pthread_self(), LOG_DEBUG)
#define LOGW LogInfo(__FILE__, __LINE__, __FUNCTION__, getpid(), pthread_self(), LOG_WARNING)
#define LOGE LogInfo(__FILE__, __LINE__, __FUNCTION__, getpid(), pthread_self(), LOG_ERROR)
#define LOGF LogInfo(__FILE__, __LINE__, __FUNCTION__, getpid(), pthread_self(), LOG_FATAL)

#define DUMPI(data, size) CLogServer::Trace(LogInfo(__FILE__, __LINE__, __FUNCTION__, getpid(), pthread_self(), LOG_INFO, data, size))
#define DUMPD(data, size) CLogServer::Trace(LogInfo(__FILE__, __LINE__, __FUNCTION__, getpid(), pthread_self(), LOG_DEBUG, data, size))
#define DUMPW(data, size) CLogServer::Trace(LogInfo(__FILE__, __LINE__, __FUNCTION__, getpid(), pthread_self(), LOG_WARNING, data, size))
#define DUMPE(data, size) CLogServer::Trace(LogInfo(__FILE__, __LINE__, __FUNCTION__, getpid(), pthread_self(), LOG_ERROR, data, size))
#define DUMPF(data, size) CLogServer::Trace(LogInfo(__FILE__, __LINE__, __FUNCTION__, getpid(), pthread_self(), LOG_FATAL, data, size))
#endif