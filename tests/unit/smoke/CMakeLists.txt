find_package(wil CONFIG REQUIRED)

gp_add_test(
    NAME smoke
    SOURCES
        smoke_test.cpp
    DEPS
        WIL::WIL
)
