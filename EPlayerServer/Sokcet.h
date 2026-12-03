#pragma once
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <string>
#include <fcntl.h>
#include <errno.h>  // 用于 errno
#include <stdio.h>  // 用于 printf

// ==========================================
// 定义 Socket 库的调试输出宏
// ==========================================
#define SOCK_LOG(fmt, ...) \
    printf("[Socket库] %s(%d):<%s> " fmt "\n", __FILE__, __LINE__, __FUNCTION__, ##__VA_ARGS__)

// 缓冲区类
class Buffer :public std::string {
public:
	Buffer() :std::string() {}
	Buffer(size_t size) :std::string() { resize(size); }
	Buffer(const std::string& str) :std::string(str) {}
	Buffer(const char* str) :std::string(str ? str : "") {}
	Buffer(const char* str, size_t length) :std::string() {
		resize(length);
		memcpy((char*)c_str(), str, length);
	}

	Buffer(const char* begin,const char* end) :std::string() {
		int len = end - begin;
		if (len > 0) {
			resize(len);
			memcpy((char*)c_str(), begin, len);
		}
	}

	operator char* () { return (char*)c_str(); }
	operator const char* () const { return c_str(); }

	char* data() { return &(*this)[0]; } // C++17 之后可以直接用 std::string::data()
};

// 通过按位或组合：
enum SockAttr {
	SOCK_ISSERVER = 1,//是否服务器 1表示是 0表示客户端
	SOCK_ISNONBLOCK = 2,//是否阻塞 1表示非阻塞 0表示阻塞
	SOCK_ISUDP = 4,//是否为UDP 1表示udp 0表示tcp
	SOCK_ISIP = 8, // 是否伟IP协议 1表示IP协议 0表示本地套接字
};

// sock相关参数类
class CSockParam {
public:
	CSockParam() {
		bzero(&addr_in, sizeof(addr_in));
		bzero(&addr_un, sizeof(addr_un));
		port = -1;
		attr = 0; // 默认为客户端 阻塞 tcp
	}
	// 网络套接字，需要端口
	CSockParam(const Buffer& ip, short port, int attr) {
		this->ip = ip;
		this->port = port;
		this->attr = attr;
		addr_in.sin_family = AF_INET;
		addr_in.sin_port = port;
		addr_in.sin_addr.s_addr = inet_addr(ip);
	}

	CSockParam(const sockaddr_in* addrin, int attr) {
		this->ip = ip;
		this->port = port;
		this->attr = attr;
		memcpy(&addr_in, addrin, sizeof(addr_in));
	}
	// 本地套接字
	CSockParam(const Buffer& path, int attr) {
		ip = path;
		addr_un.sun_family = AF_UNIX;
		strcpy(addr_un.sun_path, path);
		this->attr = attr;
	}

	~CSockParam() {}
	CSockParam(const CSockParam& param) {
		ip = param.ip;
		port = param.port;
		attr = param.attr;
		memcpy(&addr_in, &param.addr_in, sizeof(addr_in));
		memcpy(&addr_un, &param.addr_un, sizeof(addr_un));
	}
public:
	CSockParam& operator=(const CSockParam& param) {
		if (this != &param) {
			ip = param.ip;
			port = param.port;
			attr = param.attr;
			memcpy(&addr_in, &param.addr_in, sizeof(addr_in));
			memcpy(&addr_un, &param.addr_un, sizeof(addr_un));
		}
		return *this;
	}

	sockaddr* addrin() { return (sockaddr*)&addr_in; }
	sockaddr* addrun() { return (sockaddr*)&addr_un; }

public:
	sockaddr_in addr_in;
	sockaddr_un addr_un;
	Buffer ip;
	short port;
	int attr;
};

class CSocketBase {
public:
	CSocketBase() {
		m_socket = -1;
		m_status = 0; // 初始状态为 0 (未初始化)
	}
	virtual ~CSocketBase() {
		Close();
	}
public:
	virtual int Init(const CSockParam& param) = 0;
	virtual int Link(CSocketBase** pClient = NULL) = 0;
	virtual int Send(const Buffer& data) = 0;
	virtual int Recv(Buffer& data) = 0;

	operator int() { return m_socket; }

	virtual int Close() {
		m_status = 3;
		if (m_socket != -1) {
			// ⚠️ 修复：只有服务端在关闭时，才去删除本地的 socket 文件, 不是网络是本地
			if (m_param.attr & SOCK_ISSERVER && (m_param.attr & SOCK_ISIP) == 0) {
				SOCK_LOG("服务端关闭，清理 Socket 文件: %s", m_param.ip.c_str());
				unlink(m_param.ip.c_str());
			}
			int fd = m_socket;
			m_socket = -1;
			close(fd);
		}
		return 0; // 【修复】补充缺失的返回值，消除编译器警告
	}

	virtual operator const  sockaddr_in* () const { return &m_param.addr_in; }
	virtual operator   sockaddr_in* ()  { return &m_param.addr_in; }
protected:
	int m_socket;     // 套接字描述符
	int m_status;     // 状态: 0未初始化, 1已初始化, 2已连接, 3已关闭
	CSockParam m_param; // 初始化参数
};

class CLocalSocket :public CSocketBase {
public:
	CLocalSocket() :CSocketBase() {}
	CLocalSocket(int sock) :CSocketBase() {
		m_socket = sock;
		m_status = 2; // accept 出来的 socket 直接处于已连接状态
	}

	virtual ~CLocalSocket() {
		Close();
	}
public:
	// 初始化: 服务器 (创建/bind/listen) 或 客户端 (创建)
	virtual int Init(const CSockParam& param) {
		if (m_status != 0) {
			SOCK_LOG("错误：重复初始化！当前状态: %d", m_status);
			return -1;
		}
		m_param = param;
		int type = (m_param.attr & SOCK_ISUDP) ? SOCK_DGRAM : SOCK_STREAM;

		if (m_socket == -1) {

			m_socket = socket(PF_LOCAL, type, 0);
		}
		else {
			m_status = 2;
		}

		if (m_socket == -1) {
			SOCK_LOG("错误：socket() 创建失败，errno: %d", errno);
			return -2;
		}

		int ret = 0;
		// 若是服务端
		if (m_param.attr & SOCK_ISSERVER) {
			ret = bind(m_socket, m_param.addrun(), sizeof(sockaddr_un));
			if (ret == -1) {
				SOCK_LOG("错误：bind() 失败，路径: %s, errno: %d", m_param.ip.c_str(), errno);
				return -3;
			}
			ret = listen(m_socket, 32);
			if (ret == -1) {
				SOCK_LOG("错误：listen() 失败，errno: %d", errno);
				return -4;
			}
			SOCK_LOG("服务端 Socket 初始化成功 (已绑定 & 监听)，路径: %s, fd: %d", m_param.ip.c_str(), m_socket);
		}

		// 设置非阻塞
		if (m_param.attr & SOCK_ISNONBLOCK) {
			int option = fcntl(m_socket, F_GETFL);
			if (option == -1) {
				SOCK_LOG("错误：fcntl(F_GETFL) 失败，errno: %d", errno);
				return -5;
			}
			option |= O_NONBLOCK;
			ret = fcntl(m_socket, F_SETFL, option);
			if (ret == -1) {
				SOCK_LOG("错误：fcntl(F_SETFL) 失败，errno: %d", errno);
				return -6;
			}
		}

		if (m_status == 0) {
			m_status = 1; // 标记为已初始化
		}
		return 0;
	}

	// 连接: 服务器 accept 客户端 connect
	virtual int Link(CSocketBase** pClient = NULL) {
		if (m_status <= 0 || m_socket == -1) {
			SOCK_LOG("错误：调用 Link 前未初始化，当前状态: %d", m_status);
			return -1;
		}
		int ret = 0;
		if (m_param.attr & SOCK_ISSERVER) {
			if (pClient == NULL) return -2;
			CSockParam param;
			socklen_t len = sizeof(sockaddr_un);
			int fd = accept(m_socket, param.addrun(), &len);
			if (fd == -1) {
				// 在 Epoll 多路复用中，非阻塞 accept 失败很常见，不一定是严重错误
				if (errno != EAGAIN && errno != EWOULDBLOCK) {
					SOCK_LOG("错误：accept() 失败，errno: %d", errno);
				}
				return -3;
			}
			*pClient = new CLocalSocket(fd);
			if (*pClient == NULL) return -4;

			SOCK_LOG("服务端 accept() 成功，产生新连接，新 fd: %d", fd);
		}
		else {
			ret = connect(m_socket, m_param.addrun(), sizeof(sockaddr_un));
			if (ret != 0) {
				SOCK_LOG("错误：客户端 connect() 失败，目标路径: %s, errno: %d", m_param.ip.c_str(), errno);
				return -6;
			}
			SOCK_LOG("客户端 connect() 成功，连接到: %s, fd: %d", m_param.ip.c_str(), m_socket);
		}
		m_status = 2;
		return 0;
	}

	virtual int Send(const Buffer& data) {
		if (m_status < 2 || m_socket == -1) {
			SOCK_LOG("错误：Socket 未连接，无法发送数据。当前状态: %d", m_status);
			return -1;
		}
		ssize_t index = 0;
		while (index < (ssize_t)data.size()) {
			ssize_t len = write(m_socket, data + index, data.size() - index);
			if (len == 0) {
				SOCK_LOG("警告：write() 返回 0，对端可能已关闭");
				return -2;
			}
			if (len < 0) {
				// 遇到非阻塞没写完的情况，稍后继续写（如果是阻塞模式通常不会发生，但非阻塞可能会）
				if (errno == EAGAIN || errno == EWOULDBLOCK) {
					continue;
				}
				SOCK_LOG("错误：write() 发送失败，errno: %d", errno);
				return -3;
			}
			index += len;
		}
		// 注意：这里输出可能非常频繁，如果不需要可以注释掉
		// SOCK_LOG("发送成功，字节数: %d", (int)index);
		return (int)index;
	}

	virtual int Recv(Buffer& data) {
		if (m_status < 2 || m_socket == -1) return -1;
		ssize_t len = read(m_socket, data.data(), data.size());

		if (len > 0) {
			data.resize(len);
			return (int)len;
		}
		if (len == 0) {
			SOCK_LOG("客户端断开连接 (read 返回 0)，fd: %d", m_socket);
			return 0; // 真正的断开连接
		}

		// len < 0
		if (errno == EINTR || (errno == EAGAIN) || (errno == EWOULDBLOCK)) {
			// ⚠️ 非阻塞读没数据时的正常情况，不打印以免刷屏
			return -1;
		}

		SOCK_LOG("错误：read() 发生严重网络错误，errno: %d", errno);
		return -2; // 发生严重网络错误
	}

	virtual int Close() {
		return CSocketBase::Close();
	}
};



class CSocket :public CSocketBase {
public:
	CSocket() :CSocketBase() {}
	CSocket(int sock) :CSocketBase() {
		m_socket = sock;
		m_status = 2; // accept 出来的 socket 直接处于已连接状态
	}


	virtual ~CSocket() {
		Close();
	}
public:
	// 初始化: 服务器 (创建/bind/listen) 或 客户端 (创建)
	virtual int Init(const CSockParam& param) {
		if (m_status != 0) {
			SOCK_LOG("错误：重复初始化！当前状态: %d", m_status);
			return -1;
		}
		m_param = param;
		int type = (m_param.attr & SOCK_ISUDP) ? SOCK_DGRAM : SOCK_STREAM;

		if (m_socket == -1) {
			m_socket = socket(PF_LOCAL, type, 0);
		}
		else {
			m_status = 2;
		}

		if (m_socket == -1) {
			SOCK_LOG("错误：socket() 创建失败，errno: %d", errno);
			return -2;
		}

		int ret = 0;
		// 若是服务端
		if (m_param.attr & SOCK_ISSERVER) {

			if (param.attr & SOCK_ISIP) {
				ret = bind(m_socket, m_param.addrin(), sizeof(sockaddr_in));
			}
			else
			{
				ret = bind(m_socket, m_param.addrun(), sizeof(sockaddr_un));
			}

			if (ret == -1) {
				SOCK_LOG("错误：bind() 失败，路径: %s, errno: %d", m_param.ip.c_str(), errno);
				return -3;
			}
			ret = listen(m_socket, 32);
			if (ret == -1) {
				SOCK_LOG("错误：listen() 失败，errno: %d", errno);
				return -4;
			}
			SOCK_LOG("服务端 Socket 初始化成功 (已绑定 & 监听)，路径: %s, fd: %d", m_param.ip.c_str(), m_socket);
		}

		// 设置非阻塞
		if (m_param.attr & SOCK_ISNONBLOCK) {
			int option = fcntl(m_socket, F_GETFL);
			if (option == -1) {
				SOCK_LOG("错误：fcntl(F_GETFL) 失败，errno: %d", errno);
				return -5;
			}
			option |= O_NONBLOCK;
			ret = fcntl(m_socket, F_SETFL, option);
			if (ret == -1) {
				SOCK_LOG("错误：fcntl(F_SETFL) 失败，errno: %d", errno);
				return -6;
			}
		}

		if (m_status == 0) {
			m_status = 1; // 标记为已初始化
		}
		return 0;
	}

	// 连接: 服务器 accept 客户端 connect
	virtual int Link(CSocketBase** pClient = NULL) {
		if (m_status <= 0 || m_socket == -1) {
			SOCK_LOG("错误：调用 Link 前未初始化，当前状态: %d", m_status);
			return -1;
		}
		int ret = 0;
		if (m_param.attr & SOCK_ISSERVER) {
			if (pClient == NULL) return -2;
			CSockParam param;
			int fd = -1;
			socklen_t len = 0;
			if (m_param.attr & SOCK_ISIP) {// 网络套接字
				param.attr |= SOCK_ISIP;
				len = sizeof(sockaddr_in);
				fd = accept(m_socket, param.addrin(), &len);
			}
			else
			{// 本地套接字
				len = sizeof(sockaddr_un);
				fd = accept(m_socket, param.addrun(), &len);
			}
			if (fd == -1) {
				// 在 Epoll 多路复用中，非阻塞 accept 失败很常见，不一定是严重错误
				if (errno != EAGAIN && errno != EWOULDBLOCK) {
					SOCK_LOG("错误：accept() 失败，errno: %d", errno);
				}
				return -3;
			}
			*pClient = new CSocket(fd);
			if (*pClient == NULL) return -4;
			ret = (*pClient)->Init(param);
			if (ret != 0) {
				delete (*pClient);
				*pClient = NULL;
				SOCK_LOG("服务端 accept() 成功，产生新连接，新 fd: %d", fd);
				return -5;
			}
			SOCK_LOG("服务端 accept() 成功，产生新连接，新 fd: %d", fd);
		}
		else {
			if (m_param.attr & SOCK_ISIP) {// 网络套接字
				ret = connect(m_socket, m_param.addrin(), sizeof(sockaddr_in));
			}
			else
			{
				ret = connect(m_socket, m_param.addrun(), sizeof(sockaddr_un));

			}
			if (ret != 0) {
				SOCK_LOG("错误：客户端 connect() 失败，目标路径: %s, errno: %d", m_param.ip.c_str(), errno);
				return -6;
			}
			SOCK_LOG("客户端 connect() 成功，连接到: %s, fd: %d", m_param.ip.c_str(), m_socket);
		}
		m_status = 2;
		return 0;
	}

	virtual int Send(const Buffer& data) {
		if (m_status < 2 || m_socket == -1) {
			SOCK_LOG("错误：Socket 未连接，无法发送数据。当前状态: %d", m_status);
			return -1;
		}
		ssize_t index = 0;
		while (index < (ssize_t)data.size()) {
			ssize_t len = write(m_socket, data + index, data.size() - index);
			if (len == 0) {
				SOCK_LOG("警告：write() 返回 0，对端可能已关闭");
				return -2;
			}
			if (len < 0) {
				// 遇到非阻塞没写完的情况，稍后继续写（如果是阻塞模式通常不会发生，但非阻塞可能会）
				if (errno == EAGAIN || errno == EWOULDBLOCK) {
					continue;
				}
				SOCK_LOG("错误：write() 发送失败，errno: %d", errno);
				return -3;
			}
			index += len;
		}
		// 注意：这里输出可能非常频繁，如果不需要可以注释掉
		// SOCK_LOG("发送成功，字节数: %d", (int)index);
		return (int)index;
	}

	virtual int Recv(Buffer& data) {
		if (m_status < 2 || m_socket == -1) return -1;
		ssize_t len = read(m_socket, data.data(), data.size());

		if (len > 0) {
			data.resize(len);
			return (int)len;
		}
		if (len == 0) {
			SOCK_LOG("客户端断开连接 (read 返回 0)，fd: %d", m_socket);
			return 0; // 真正的断开连接
		}

		// len < 0
		if (errno == EINTR || (errno == EAGAIN) || (errno == EWOULDBLOCK)) {
			// ⚠️ 非阻塞读没数据时的正常情况，不打印以免刷屏
			return -1;
		}

		SOCK_LOG("错误：read() 发生严重网络错误，errno: %d", errno);
		return -2; // 发生严重网络错误
	}

	virtual int Close() {
		return CSocketBase::Close();
	}
};