# This file is part of Telegram Desktop,
# the official desktop application for the Telegram messaging service.
#
# For license and copyright information please follow this link:
# https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL

include(cmake/lib_widget_helper_rust.cmake)

add_library(deltagram_widget SHARED)
init_target(deltagram_widget)

target_sources(deltagram_widget PRIVATE
    "${src_loc}/_other/widget_helper_android.cpp"
    "${src_loc}/_other/widget_helper_rust.cpp"
    "${src_loc}/platform/posix/widget_channel_posix.cpp"
)
target_include_directories(deltagram_widget PRIVATE "${src_loc}")
target_compile_definitions(deltagram_widget PRIVATE
    TDESKTOP_APP_VERSION=${desktop_app_version_int}
)
target_link_libraries(deltagram_widget PRIVATE
    tdesktop::lib_widget_sandbox_platform
    tdesktop::lib_widget_helper_rust
    desktop-app::external_gsl
    log
)
add_dependencies(Telegram deltagram_widget)
set_property(TARGET Telegram APPEND PROPERTY QT_ANDROID_EXTRA_LIBS
    "$<TARGET_FILE:deltagram_widget>"
)
