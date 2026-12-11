# base/ipc：跨进程共享内存、无锁顺序锁、命名同步对象与长度前缀命名管道静态库

if(NOT TARGET WIL::WIL)
    find_package(wil CONFIG REQUIRED)
endif()

gp_add_library(
    NAME base_ipc
    SOURCES
        src/message_pipe.cpp
        src/named_objects.cpp
        src/security.cpp
        src/shared_memory.cpp
    PUBLIC_DEPS
        gp::base_core
        WIL::WIL
    PRIVATE_DEPS
        advapi32
)
