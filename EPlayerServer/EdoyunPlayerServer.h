#pragma once
#include "CServer.h"
#include <map>
#include "LogServer.h"

class CEdoyunPlayerServer :public CBusiness {
public:
	CEdoyunPlayerServer(unsigned count) :CBusiness() {
		m_count = count;
	};
	~CEdoyunPlayerServer() {
		m_epoll.Close();
		m_pool.Close();
		for (auto it : m_mapClients) {
			if (it.second) {
				delete it.second;
			}
		}
		m_mapClients.clear();
	}
	virtual int BusinessProcess(CProcess* proc) {
		//using namespace std::placeholders;
		int ret = 0;

		// 设置占位符
		//ret = setConnectedCallback(&CEdoyunPlayerServer::Connected, this,_1);
		//ret = setRecvCallback(&CEdoyunPlayerServer::Recved, this, _1, _2);
		ret = setConnectedCallback(&CEdoyunPlayerServer::Connected, this);
		ret = setRecvCallback(&CEdoyunPlayerServer::Recved, this);

		ret = m_epoll.Create(m_count);
		if (ret != 0)return -1;
		ret = m_pool.Start(m_count);
		if (ret != 0)return -2;

		for (size_t i = 0; i < m_count; i++)
		{
			ret = m_pool.AddTask(&CEdoyunPlayerServer::ThreadFunc, this);
			if (ret != 0) return -3;
		}

		// 不停的收客户端sock 并加入epoll
		int sock = 0;
		sockaddr_in addrin;
		while (m_epoll!=-1) {
			int ret = proc->RecvSocket(sock,&addrin);
			if (ret < 0 || sock == 0)break;
			CSocketBase* pClient = new CSocket(sock);
			if (pClient == NULL) continue;
			ret = pClient->Init(CSockParam(&addrin, SOCK_ISIP));

			ret = m_epoll.Add(sock, EpollData((void*)pClient));
			if (m_connectedcallback) {
				(*m_connectedcallback)(pClient);
			}
			if (ret < 0) {
				//TRACEW("");
				continue;
			}
		}
	}

private:
	int Connected() {

	}

	int Recved() {

	}

private:
	int ThreadFunc() {
		int ret = 0;
		EPEvents events;
		while (m_epoll != -1) {
			ssize_t size = m_epoll.WaitEvents(events);
			if (size < 0)break;
			if (size > 0) {
				for (ssize_t i = 0; i < size; i++)
				{
					if (events[i].events & EPOLLERR) {
						break;
					}
					else if (events[i].events & EPOLLIN) {
						CSocketBase* pClient = (CSocketBase*)events[i].data.ptr;
						if (pClient) {
							Buffer data; // 收取传递过来的套接字
							ret = pClient->Recv(data);
							if (m_recvcallback) {
								(*m_recvcallback)(pClient,data);
							}
						}
					}
				}
			}
		}
		return 0;
	}
private:
	CEpoll m_epoll;
	CThreadPool m_pool;
	std::map<int, CSocketBase*> m_mapClients;
	unsigned m_count;
};