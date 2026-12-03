#pragma once
#include "Epoll.h"
#include "Thread.h"
#include "CFunction.h"
#include "Sokcet.h"

#include <stdio.h>
#include <pthread.h>
#include <unistd.h>
#include <ctime>
#include <cstdarg>

// ==========================================
// 1. 定义统一的调试输出宏
// ==========================================
// 格式：[线程池模块] 文件名(行号):<函数名> [线程ID] 日志内容
#define LOG_POOL(fmt, ...) \
    printf("[线程池] %s(%d):<%s> [TID:0x%lx] " fmt "\n", \
           __FILE__, __LINE__, __FUNCTION__, (unsigned long)pthread_self(), ##__VA_ARGS__)

class CThreadPool
{
public:
	// 初始化成员，生成唯一 Unix socket 路径 m_path
	CThreadPool() {
		m_server = NULL;
		timespec tp = { 0,0 };
		clock_gettime(CLOCK_REALTIME, &tp);
		char* buf = NULL;
		asprintf(&buf, "%d.%d.sock", tp.tv_sec % 100000, tp.tv_nsec % 1000000);
		if (buf != NULL) {
			m_path = buf;
			free(buf);
		}
		LOG_POOL("初始化完成，生成 Socket 路径: %s", m_path.c_str());
		usleep(1);
	}

	~CThreadPool() {
		LOG_POOL("开始析构...");
		Close();
	}

	CThreadPool(const CThreadPool&) = delete;
	CThreadPool& operator=(const CThreadPool&) = delete;

public:
	// 启动线程池
	int Start(unsigned count) {
		LOG_POOL("准备启动，工作线程数: %u", count);
		int ret = 0;
		if (m_server != NULL) return -1;
		if (m_path.size() == 0) return -2;

		m_server = new CLocalSocket();
		if (m_server == NULL) return -3;

		ret = m_server->Init(CSockParam(m_path, SOCK_ISSERVER));
		if (ret != 0) {
			LOG_POOL("错误：Socket 初始化失败，错误码: %d", ret);
			return -4;
		}

		ret = m_epoll.Create(count);
		if (ret != 0) {
			LOG_POOL("错误：Epoll 创建失败，错误码: %d", ret);
			return -5;
		}

		ret = m_epoll.Add(*m_server, EpollData((void*)m_server));
		if (ret != 0) {
			LOG_POOL("错误：监听 Socket 加入 Epoll 失败，错误码: %d", ret);
			return -6;
		}

		m_threads.resize(count);
		// 创建count个线程，并加入线程池子，每个线程都是一个Server，来接收Client
		for (unsigned i = 0; i < count; i++) {
			m_threads[i] = new CThread(&CThreadPool::TaskDispatch, this);
			if (m_threads[i] == NULL) return -7;

			ret = m_threads[i]->Start();
			if (ret != 0) {
				LOG_POOL("错误：工作线程 %u 启动失败，错误码: %d", i, ret);
				return -8;
			}
			LOG_POOL("工作线程 %u 已拉起。", i);
		}
		LOG_POOL("启动完成，正在等待任务...");
		return 0;
	}

	// 关闭
	void Close() {
		LOG_POOL("正在关闭，清理资源...");
		m_epoll.Close();
		if (m_server) {
			CSocketBase* p = m_server;
			m_server = NULL;
			delete p;
		}
		for (auto thread : m_threads) {
			if (thread) delete thread;
		}
		m_threads.clear();

		// 只有文件存在才 unlink，防止删除失败
		if (access(m_path.c_str(), F_OK) == 0) {
			unlink(m_path.c_str());
		}
		LOG_POOL("关闭完成。");
	}

	// 添加任务（客户端调用）
	template<typename _FUNCTION_, typename..._ARGS_>
	int AddTask(_FUNCTION_ func, _ARGS_... args) {
		static thread_local CLocalSocket client; // 每个线程独立的客户端连接
		int ret = 0;

		// 如果还没连接，先建立连接
		if (client == -1) {
			LOG_POOL("尝试连接线程池...");
			ret = client.Init(CSockParam(m_path, 0));
			if (ret != 0) {
				LOG_POOL("连接失败，Init 错误码: %d", ret);
				return -1;
			}
			ret = client.Link();
			if (ret != 0) {
				LOG_POOL("连接失败，Link 错误码: %d", ret);
				return -2;
			}
			LOG_POOL("连接成功!");
		}

		// ⚠️【极度危险警告】⚠️
		// 如果服务端和客户端在【同一个进程的不同线程】中，这样写没问题。
		// 如果它们处于【不同的进程】，传递内存指针必然导致另一进程访问非法地址（Segment Fault）。
		CFunctionBase* base = new CFunction<_FUNCTION_, _ARGS_...>(func, args...);
		if (base == NULL) return -3;

		Buffer data(sizeof(base));
		memcpy(data, &base, sizeof(base)); // 只发送了 8 字节的指针

		ret = client.Send(data);
		if (ret <= 0) {
			LOG_POOL("发送任务失败，返回码: %d", ret);
			delete base;
			return -4;
		}

		LOG_POOL("成功发送任务指针: %p, 大小: %zu 字节", (void*)base, sizeof(base));
		return 0;
	}

	int Size() const {
		return m_threads.size();
	}

private:
	// 任务分发/处理（服务端线程调用）
	int TaskDispatch() {
		LOG_POOL("工作线程开始运行，等待 Epoll 事件...");

		while (m_epoll != -1) {
			EPEvents events;
			int ret = 0;
			// 注意：WaitEvents 如果是阻塞的，在这卡住是正常的
			ssize_t esize = m_epoll.WaitEvents(events);

			if (esize > 0) {
				for (ssize_t i = 0; i < esize; i++) {
					if (events[i].events & EPOLLIN) {
						CSocketBase* pClient = NULL;

						// 1. 有新的客户端连入
						if (events[i].data.ptr == m_server) {
							ret = m_server->Link(&pClient);
							if (ret != 0) {
								LOG_POOL("警告：接收新连接失败，错误码: %d", ret);
								continue;
							}

							LOG_POOL("接收到新连接，客户端句柄: %p", (void*)pClient);
							ret = m_epoll.Add(*pClient, EpollData((void*)pClient));
							if (ret != 0) {
								LOG_POOL("错误：新连接加入 Epoll 失败，错误码: %d", ret);
								delete pClient;
								continue;
							}
						}
						// 2. 客户端发送了数据（任务指针）
						else {
							pClient = (CSocketBase*)events[i].data.ptr;
							if (pClient) {
								CFunctionBase* base = NULL;
								Buffer data(sizeof(base));
								ret = pClient->Recv(data);

								if (ret <= 0) {
									// 客户端断开或网络错误
									LOG_POOL("客户端断开连接，句柄: %p, ret: %d", (void*)pClient, ret);
									m_epoll.Del(*pClient);
									delete pClient;
									continue;
								}

								// 接收指针
								memcpy(&base, (char*)data, sizeof(base));
								if (base != NULL) {
									LOG_POOL("收到任务，准备执行指针: %p", (void*)base);
									(*base)(); // 执行任务
									LOG_POOL("任务执行完毕，清理指针: %p", (void*)base);
									delete base;
								}
								else {
									LOG_POOL("警告：收到空指针任务！");
								}
							}
						}
					}
				}
			}
		}
		LOG_POOL("工作线程退出。");
		return 0;
	}

private:
	CEpoll m_epoll;
	std::vector<CThread*> m_threads;
	CSocketBase* m_server;
	Buffer m_path;
};