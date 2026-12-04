#pragma once
#include "Sokcet.h"
#include "Epoll.h"
#include "ThreadPool.h"
#include "Process.h"



template<typename _FUNCTION_, typename... _ARGS_>
class CConnectCallbackFunction :public CFunctionBase {
public:

	std::function<int(CSocketBase*)> m_binder;

	CConnectCallbackFunction(_FUNCTION_ func, _ARGS_... args) {
		// 1. 先用 bind 将用户传入的前置参数（如 this 指针）绑定好
		auto bound_func = std::bind(func, args...);

		// 2. 使用 Lambda 捕获这个已绑定的函数对象
		// 将 (CSocketBase*, const Buffer&) 完美转发给 bound_func
		m_binder = [bound_func](CSocketBase* pClient) -> int {
			return bound_func(pClient);
			};

	}

	virtual ~CConnectCallbackFunction() {}

	// 绑定之后还可以继续传递参数
	virtual int operator()(CSocketBase* pClient) {
		if (m_binder) {
			return m_binder(pClient);
		}
		return -1;
	}
};


template<typename _FUNCTION_, typename... _ARGS_>
class CRecvCallbackFunction :public CFunctionBase {
public:

	std::function<int(CSocketBase*, const Buffer&)> m_binder;

	CRecvCallbackFunction(_FUNCTION_ func, _ARGS_... args) {
		// 1. 先用 bind 将用户传入的前置参数（如 this 指针）绑定好
		auto bound_func = std::bind(func, args...);

		// 2. 使用 Lambda 捕获这个已绑定的函数对象
		// 将 (CSocketBase*, const Buffer&) 完美转发给 bound_func
		m_binder = [bound_func](CSocketBase* pClient, const Buffer& buf) -> int {
			return bound_func(pClient, buf);
			};
	}

	virtual ~CRecvCallbackFunction() {}

	// 绑定之后还可以继续传递参数
	virtual int operator()(CSocketBase* pClient, const Buffer& buff) {
		if (m_binder) {
			return m_binder(pClient, buff);
		}
		return -1;
	}
};



// 业务接口
class CBusiness {
public:
	CBusiness() :m_connectedcallback(NULL),
		m_recvcallback(NULL) {
		
	};
	virtual int BusinessProcess(CProcess* process) = 0;
	template<typename _FUNCTION_, typename... _ARGS_>
	int setConnectedCallback(_FUNCTION_ func, _ARGS_... args) {
		m_connectedcallback = new CConnectCallbackFunction<_FUNCTION_, _ARGS_...>(func, args...);
		if (m_connectedcallback == NULL) return -1;
		return 0;
	}

	template<typename _FUNCTION_, typename... _ARGS_>
	int setRecvCallback(_FUNCTION_ func, _ARGS_... args) {
		m_recvcallback = new CRecvCallbackFunction<_FUNCTION_, _ARGS_...>(func, args...);
		if (m_recvcallback == NULL) return -1;
		return 0;
	}
protected:
	CFunctionBase* m_connectedcallback;
	CFunctionBase* m_recvcallback;
};


class CServer
{
public:
	CServer();
	~CServer();
	CServer(const CServer&) = delete;
	CServer& operator=(const CServer&) = delete;
public:
	int Init(CBusiness* business,const Buffer& ip = "127.0.0.1",short port = 9527);
	int Run();
	int Close();
private:
	int ThreadFunc();
private:
	CThreadPool m_pool;
	CSocketBase* m_server;
	CEpoll m_epoll;
	CProcess m_process;
	CBusiness* m_business;
};

