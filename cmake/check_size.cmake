# Falha o build se o executável passar do limite.
file(SIZE "${EXE}" sz)
math(EXPR kb "${sz} / 1024")
message(STATUS "text.exe: ${sz} bytes (${kb} KB), limite ${MAX} bytes")
if(sz GREATER MAX)
  message(FATAL_ERROR "text.exe tem ${sz} bytes, acima do limite de ${MAX} bytes")
endif()
