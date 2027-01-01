# This file is part of Desktop App Toolkit,
# a set of libraries for developing nice desktop applications.
#
# For license and copyright information please follow this link:
# https://github.com/desktop-app/legal/blob/master/LEGAL

add_library(common_options INTERFACE)
add_library(desktop-app::common_options ALIAS common_options)

target_compile_definitions(common_options
INTERFACE
    $<$<CONFIG:Debug>:_DEBUG>
    QT_NO_KEYWORDS
    QT_NO_CAST_FROM_BYTEARRAY
    QT_DEPRECATED_WARNINGS_SINCE=0x051500
)

if (DESKTOP_APP_DISABLE_PRIVATE_QT_API)
    target_compile_definitions(common_options
    INTERFACE
        DESKTOP_APP_DISABLE_PRIVATE_QT_API
    )
endif()

if (WIN32)
    include(cmake/options_win.cmake)
elseif (APPLE)
    include(cmake/options_mac.cmake)
elseif (ANDROID)
    if (NOT DESKTOP_APP_USE_PACKAGED)
        message(FATAL_ERROR "Android requires DESKTOP_APP_USE_PACKAGED and Android builds of the dependencies.")
    endif()
    target_compile_options(common_options INTERFACE -fPIC)
    target_link_libraries(common_options INTERFACE ${CMAKE_DL_LIBS})
elseif (LINUX)
    include(cmake/options_linux.cmake)
else()
    message(FATAL_ERROR "Unknown platform type")
endif()
