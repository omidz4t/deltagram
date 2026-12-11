# Speech language identification (tinylid) is disabled in Deltagram.
add_library(external_tinylid INTERFACE IMPORTED GLOBAL)
add_library(desktop-app::external_tinylid ALIAS external_tinylid)
