# Speech-to-text / dictation (tinyasr) is disabled in Deltagram.
add_library(external_tinyasr INTERFACE IMPORTED GLOBAL)
add_library(desktop-app::external_tinyasr ALIAS external_tinyasr)
