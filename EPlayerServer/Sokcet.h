#pragma once
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <string>
#include <fcntl.h>
// 缓冲区类
class Buffer :public std::string {
public:
	Buffer() :std::string() {}
	Buffer(size_t size) :std::string() { resize(size); }
	Buffer(const std::string& str) :std::string(str) {}
	Buffer(const char* str) :std::string(str ? str : "") {}

	operator char* () { return (char*)c_str(); }
	operator const char* () const{ return c_str(); }

	char* data() { return &(*this)[0]; } // C++17 之后可以直接用 std::string::data()
};

enum SockAttr {
	SOCK_ISSERVER = 1,//是否服务器 1表示是 0表示客户端
	SOCK_ISNONBLOCK = 2,//是否阻塞 1表示非阻塞 0表示阻塞
	SOCK_ISUDP = 4,//是否为UDP 1表示udp 0表示tcp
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
	CSockParam(const Buffer& ip,short port,int attr) {
		this->ip = ip;
		this->port = port;
		this->attr = attr;
		addr_in.sin_family = AF_INET;
		addr_in.sin_port = port;
		addr_in.sin_addr.s_addr = inet_addr(ip);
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
		memcpy(&addr_in, &param.addr_in,
			sizeof(addr_in));
		memcpy(&addr_un, &param.addr_un,
			sizeof(addr_un));
	}
public:
	CSockParam& operator=(const CSockParam& param) {
		if (this != &param) {
			ip = param.ip;
			port = param.port;
			attr = param.attr;
			memcpy(&addr_in, &param.addr_in,
				sizeof(addr_in));
			memcpy(&addr_un, &param.addr_un,
				sizeof(addr_un));
		}
		return *this;
	}

	sockaddr* addrin() {
		return (sockaddr*)&addr_in;
	}
	sockaddr* addrun() {
		return (sockaddr*)&addr_un;
	}

public:
	// 网络通信地址结构
	sockaddr_in addr_in;
	// sockaddr_un 则用于 Unix 域协议族（AF_UNIX 或 AF_LOCAL）。
	// 这种协议专门用于同一台计算机上的进程间通信（IPC），效率很高。
	sockaddr_un addr_un;

	Buffer ip;
	//端口
	short port;
	//参考SockAttr
	int attr;

};

class CSocketBase {
public:
	CSocketBase() {
		m_socket = -1;
		m_status = 0; // 修复：初始状态改为 0 (未初始化)，否则 Init 会直接失败
	}
	virtual ~CSocketBase(){
		Close();
	}
public:
	virtual int Init(const CSockParam& param) = 0;
	virtual int Link(CSocketBase** pClient = NULL) = 0;
	virtual int Send(const Buffer& data) = 0;
	virtual int Recv(Buffer& data) = 0;
	operator int () {
		return m_socket;
	}
	virtual int Close() {
		m_status = 3;
		if (m_socket != -1) {
			// ⚠️ 修复：只有服务端在关闭时，才去删除本地的 socket 文件
			if (m_param.attr & SOCK_ISSERVER) {
				unlink(m_param.ip.c_str());
			}
			int fd = m_socket;
			m_socket = -1;
			close(fd);
		}
	}

protected:
	// 套接字描述符
	int m_socket;
	// 状态
	int m_status;
	// 初始化参数
	CSockParam m_param;
};

class CLocalSocket :public CSocketBase {

public:
	CLocalSocket():CSocketBase(){}
	CLocalSocket(int sock):CSocketBase(){
		m_socket = sock;
		m_status = 2; // 已经是一个连接好的 fd 了
	}

	virtual ~CLocalSocket() {
		Close();
	}
public:
	//初始化 服务器 套接字创建、bind、listen 客户端套接字创建
	virtual int Init(const CSockParam& param) {
		if (m_status != 0) return -1;
		m_param = param;
		int type = (m_param.attr & SOCK_ISUDP) ? SOCK_DGRAM : SOCK_STREAM;
		if (m_socket == -1) {
			m_socket = socket(PF_LOCAL, type, 0);
		}
		else
		{
			m_status = 2; // 已经处于连接状态
		}

		if (m_socket == -1) return -2;
		int ret = 0;

		// 若是服务端
		if (m_param.attr & SOCK_ISSERVER) {
			ret = bind(m_socket, m_param.addrun(), sizeof(sockaddr_un));
			if (ret == -1) return -3;
			ret = listen(m_socket, 32);
			if (ret == -1) return -4;
		}

		if (m_param.attr & SOCK_ISNONBLOCK) {
			int option = fcntl(m_socket,
				F_GETFL);
			if (option == -1)return -5;
			option |= O_NONBLOCK;
			ret = fcntl(m_socket, F_SETFL,
				option);
			if (ret == -1)return -6;
		}
		if (m_status == 0) {
			m_status = 1;
		}
		return 0;
	}

	//连接 服务器 accept 客户端 connect 对于udp这里可以忽略
	virtual int Link(CSocketBase** pClient = NULL) {
		if (m_status <= 0 || m_socket == -1) return -1;
		int ret = 0;
		if (m_param.attr & SOCK_ISSERVER) {
			if (pClient == NULL) return -2;
			CSockParam param;
			socklen_t len = sizeof(sockaddr_un);
			int fd = accept(m_socket, param.addrun(), &len);
			if (fd == -1) return -3;
			*pClient = new CLocalSocket(fd);
			if (*pClient == NULL) return -4;
			//ret = (*pClient)->Init(param);
			//if (ret != 0) {
			//	delete (*pClient);
			//	*pClient = NULL;
			//	return -5;
			//}
		}
		else
		{
			ret = connect(m_socket, m_param.addrun(), sizeof(sockaddr_un));
			if (ret != 0) return -6;
			
		}
		m_status = 2;
		return 0;
	}

	virtual int Send(const Buffer& data) {
		//printf("发送数据： %s(%d):<%s> data=%s\n", __FILE__, __LINE__, __FUNCTION__, data);
		if (m_status < 2 || m_socket == -1) return -1;
		ssize_t index = 0;
		while (index < (ssize_t)data.size()) {
			ssize_t len = write(m_socket, data + index, data.size() - index);
			if (len == 0) return -2;
			if (len < 0) return -3;
			index += len;
		}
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
			return 0; // 真正的断开连接
		}
		// len < 0
		if (errno == EINTR || (errno == EAGAIN) || (errno == EWOULDBLOCK)) {
			return -1; // ⚠️ 修复：非阻塞没数据时返回 -1，让上层知道这只是没数据，不要删对象
		}
		return -2; // 发生严重网络错误
	}

	virtual int Close() {
		return CSocketBase::Close();
	}
};