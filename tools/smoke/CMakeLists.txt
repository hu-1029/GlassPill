add_executable(gp_smoke
    main.cpp
)

target_compile_options(gp_smoke PRIVATE
    /W4
    /WX
    /permissive-
    /utf-8
)
