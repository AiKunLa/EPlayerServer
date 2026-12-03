#pragma once

#include <functional>
#include <sys/types.h>
#include <unistd.h>

class CSocketBase;
class Buffer;

class CFunctionBase {
public:
    virtual ~CFunctionBase() {}
    //virtual int operator()() = 0; //  统一的执行接口

    // 虚函数和模板函数是不能同时使用、模板类可以有虚函数·
    virtual int operator()() { return -1; }; //  
    virtual int operator()(CSocketBase*) { return -1; }; //  
    virtual int operator()(CSocketBase*,const Buffer&) { return -1; };  //  
};


template<typename _FUNCTION_, typename... _ARGS_>
class CFunction :public CFunctionBase {
public:

    std::function<int()> m_binder;

    CFunction(_FUNCTION_ func, _ARGS_... args) {
        m_binder = std::bind(func, args...);
    }

    virtual ~CFunction() {}

    virtual int operator()() {
        return m_binder();
    }
};
