gp_add_executable(
    NAME ui_gallery
    WIN32
    OUTPUT_NAME ui_gallery
    VERSION_DESCRIPTION "GlassPill UI Gallery"
    SOURCES main.cpp ui_gallery.manifest
    DEPS gp::ui_framework
)
