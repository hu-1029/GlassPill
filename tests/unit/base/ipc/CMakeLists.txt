# base/ipc 单元测试

gp_add_test(
    NAME base_ipc
    SOURCES
        message_pipe_test.cpp
        named_objects_test.cpp
        seqlock_test.cpp
        shared_memory_test.cpp
    DEPS
        gp::base_ipc
        advapi32
        ole32
)
