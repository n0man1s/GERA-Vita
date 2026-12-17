# The system's v-blank counter wraps at 16 bits (18 min 13 s), which froze the game.
# Only framepace.c may read it (fp_vcount carries it on in 32 bits); every build fails on any other call.
file(GLOB_RECURSE _f "${SRC}/*.c" "${SRC}/*.h" "${SRC}/*.inc")
foreach(_p ${_f})
  get_filename_component(_n "${_p}" NAME)
  if(NOT _n STREQUAL "framepace.c")
    file(STRINGS "${_p}" _hits REGEX "sceDisplayGetVcount(Internal)?[ \t]*\\(")
    if(_hits)
      message(FATAL_ERROR "${_n}: calls sceDisplayGetVcount: use fp_vcount() (framepace.h), the system's counter wraps at 16 bits")
    endif()
  endif()
endforeach()
