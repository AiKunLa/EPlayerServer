#pragma once
#include <map>
#include <unistd.h>
#include <pthread.h>
#include <fcntl.h>
#include <signal.h>
#include "CFunction.h"
#include <cerrno>
#include <cstdio>
// 线程封装类：保存线程函数、线程 ID、暂停状态，并通过信号实现暂停/退出控制
class CThread {
public:
	// 默认构造：线程函数为空，线程 ID 为 0，未暂停
	CThread() {
		m_function = NULL;
		m_thread = 0;
		m_bpaused = false;
	}

	// 模板构造：将可调用对象 func 和参数 args 包装成 CFunction 对象, 
	// 传递一个函数和参数，在基类中进行组合
	template<typename _FUNCTION_, typename... _ARGS_>
	CThread(_FUNCTION_ func, _ARGS_... args) :m_function(new CFunction<_FUNCTION_, _ARGS_...>(func, args...)) {
		m_thread = 0;
		m_bpaused = false;
	}

	// 析构函数：原代码为空，未释放 m_function，注意可能存在内存泄漏
	~CThread() {}

public:
	// 禁止拷贝构造
	CThread(const CThread&) = delete;

	// 禁止拷贝赋值。注意：原代码返回类型写成了 CThread，通常应为 CThread&
	CThread operator=(const CThread&) = delete;

public:
	// 设置线程执行函数：重新 new 一个 CFunction 包装 func 和 args
	// 注意：原代码未释放旧的 m_function，重复调用可能造成内存泄漏
	template<typename _FUNCTION_, typename... _ARGS_>
	int SetThreadFunc(_FUNCTION_ func, _ARGS_... args) {
		m_function = new CFunction<_FUNCTION_, _ARGS_...>(func, args...);
		if (m_function == NULL) return -1;
		return 0;
	}

	// 启动线程
	int Start() {
		pthread_attr_t attr;
		int ret = pthread_attr_init(&attr);
		if (ret != 0) return -1;

		// 设置为可 join 状态，配合 Stop() 中的 pthread_timedjoin_np 使用
		ret = pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_JOINABLE);
		if (ret != 0) {
			pthread_attr_destroy(&attr);
			return -2;
		}

		// 设置进程的作用范围
		// Linux/NPTL 通常只支持 PTHREAD_SCOPE_SYSTEM；
		// 使用 PTHREAD_SCOPE_PROCESS 可能返回 EINVAL/ENOTSUP。
		ret = pthread_attr_setscope(&attr, PTHREAD_SCOPE_SYSTEM);
		if (ret != 0) {
			pthread_attr_destroy(&attr);
			return -3;
		}

		// 创建进程
		ret = pthread_create(&m_thread, &attr, &CThread::ThreadEntry, this);
		if (ret != 0) {
			pthread_attr_destroy(&attr);
			return -4;
		}

		// 注意：这里仍有竞态：子线程可能已经结束并清理 map，
		// 父线程随后才插入 this，可能留下脏映射。
		// 建议改为在 ThreadEntry 开头由子线程注册，并对 m_mapThread 加锁。
		m_mapThread[m_thread] = this;

		ret = pthread_attr_destroy(&attr);
		if (ret != 0) return -5;

		return 0;
	}
	// 暂停/恢复线程
	int Pause() {
		if (m_thread == 0) return -1;

		// 如果当前已暂停，则恢复运行
		if (m_bpaused) {
			m_bpaused = false;
			return 0;
		}

		// 设置为暂停状态，并发送 SIGUSR1 信号；
		// 线程在信号处理函数中循环等待 m_bpaused 变为 false
		m_bpaused = true;
		int ret = pthread_kill(m_thread, SIGUSR1);

		if (ret != 0) {
			m_bpaused = false;
			return -2;
		}

		return 0;
	}

	// 停止线程
	int Stop() {
		// 注意：原逻辑只有在 m_thread != 0 时才尝试 join，
		// 若 m_thread == 0 则直接返回，疑似与“停止线程”的意图不完全一致。
		if (m_thread != 0) {
			pthread_t thread = m_thread;
			m_thread = 0;

			// 设置 join 超时时间为 100ms
			timespec ts;
			ts.tv_sec = 0;
			ts.tv_nsec = 100 * 1000000; // 100ms

			// 限时等待线程结束
			int ret = pthread_timedjoin_np(thread, NULL, &ts);

			// 如果等待超时，则分离线程并发送 SIGUSR2 强制其退出
			if (ret == ETIMEDOUT) {
				pthread_detach(thread);
				pthread_kill(thread, SIGUSR2);
			}
		}
		return 0;
	}

	// 判断线程是否有效
	// 注意：原代码返回 m_thread == 0，疑似写反；
	// 通常 m_thread != 0 才表示线程 ID 有效。
	bool isValid() const { return m_thread != 0; }

private:
	// 线程入口函数，pthread_create 会从这里开始执行
	static void* ThreadEntry(void* arg) {
		CThread* thiz = (CThread*)arg;

		// 配置信号处理动作
		struct sigaction act =
		{
			0
		};
		sigemptyset(&act.sa_mask);
		act.sa_flags = SA_SIGINFO;
		act.sa_sigaction = &CThread::Sigaction; // 绑定信号处理函数

		// 注册 SIGUSR1：用于暂停/恢复
		sigaction(SIGUSR1, &act, NULL);

		// 注册 SIGUSR2：用于线程退出
		sigaction(SIGUSR2, &act, NULL);

		// 执行用户设置的线程函数
		thiz->EnterThread();

		// 线程函数执行完成后，将线程 ID 清零
		// 注意：这里存在多线程竞态风险
		if (thiz->m_thread)thiz->m_thread = 0;

		// 从全局映射中清理当前线程记录
		pthread_t thread = pthread_self();
		auto it = m_mapThread.find(thread);
		if (it != m_mapThread.end())  m_mapThread[thread] = NULL;

		// 分离线程并退出
		pthread_detach(thread);
		pthread_exit(NULL);
	}

	// 信号处理函数：SIGUSR1 用于暂停/恢复，SIGUSR2 用于退出
	static void Sigaction(int signo, siginfo_t* info, void* context)
	{
		if (signo == SIGUSR1) {
			// 查找当前线程对应的 CThread 对象
			pthread_t thread = pthread_self();
			auto it = m_mapThread.find(thread);
			if (it != m_mapThread.end()) {
				if (it->second) {
					// 当 m_bpaused 为 true 时，循环等待，实现暂停效果；
					// 如果等待期间线程 ID 被清零，则直接退出线程。
					while (it->second->m_bpaused) {
						if (it->second->m_thread== 0) {
							pthread_exit(NULL);
						}
						usleep(1000);//1ms
					}
				}
			}
		}
		else if (signo == SIGUSR2) {//线程退出
			pthread_exit(NULL);
		}
	}

	// 进入线程后实际调用 m_function 指向的函数对象
	void EnterThread() {
		if (m_function != NULL) {
			int ret = (*m_function)();
			if (ret != 0) {
				// 注意：原 printf 的格式串有 %d，但参数列表缺少 ret，
				// 这里按原代码保留，实际使用时应补上 ret 参数。
				printf("%s(%d):[%s]ret = %d\n", __FILE__, __LINE__, __FUNCTION__);
			}
		}
	}

private:
	// 指向具体的执行类，这个类实现了 CFunctionBase
	CFunctionBase* m_function;

	// 当前线程 ID
	pthread_t m_thread;

	// 线程暂停标志：true 表示暂停，false 表示运行
	bool m_bpaused;

	// 线程 ID 到 CThread 对象的静态映射，供信号处理函数使用
	// 注意：静态成员变量通常需要在 .cpp 文件中定义，例如：
	// std::map<pthread_t, CThread*> CThread::m_mapThread;
	static std::map<pthread_t, CThread*> m_mapThread;
};