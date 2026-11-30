#pragma once

#include <functional>
#include <sys/types.h>
#include <unistd.h>

class CFunctionBase {
public:
    virtual ~CFunctionBase() {}
    virtual int operator()() = 0; //  统一的执行接口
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