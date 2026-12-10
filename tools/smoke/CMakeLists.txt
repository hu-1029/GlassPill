add_executable(gs_smoke
    main.cpp
)

target_compile_options(gs_smoke PRIVATE
    /W4
    /WX
    /permissive-
    /utf-8
)
