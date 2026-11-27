#include <cstdio>
#include <unistd.h>
#include <functional>


class CFunctionBase {
public:

};

template<typename _FUNCTION_, typename... _ARGS_>
class CFunction:public CFunctionBase {
public:
    CFunction(_FUNCTION_ func, _ARGS_... args) {

    }
    std::_Bindres_helper<int, _FUNCTION_, _ARGS_...>::type m_binder;
};

// 进程处理函数
class CProcess {
public:
    CProcess();

    template<typename _FUNCTION_,typename... _ARGS_>
    int SetEntryFunction(_FUNCTION_ func, _ARGS_... args) {
        m_func = new CFunction(func, args...);
        return 0;
    }

private:
    CFunctionBase* m_func;
};

int main()
{
    printf("%s 向你问好!\n", "EPlayerServer");
    return 0;
}