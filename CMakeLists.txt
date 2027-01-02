cmake_minimum_required(VERSION 3.20)
project(textasap VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(TEXT_TESTS "Compilar os testes" ON)
# O build falha se o executável passar deste tamanho.
set(TEXT_MAX_EXE_BYTES 307200 CACHE STRING "Limite de tamanho do text.exe em bytes")

if(MSVC)
  # Hybrid CRT: vcruntime estático + UCRT do Windows (ucrtbase.dll), sem VC++ Redistributable.
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  set(TEXT_CXX_FLAGS /W4 /permissive- /utf-8 /Zc:__cplusplus /EHsc /GR- /DUNICODE /D_UNICODE
      $<$<NOT:$<CONFIG:Debug>>:/O1 /GL /Gy /Gw>)
else()
  set(TEXT_CXX_FLAGS -Wall -Wextra -Wno-missing-field-initializers -DUNICODE -D_UNICODE
      $<$<NOT:$<CONFIG:Debug>>:-Os -ffunction-sections -fdata-sections>)
endif()

# ---------------------------------------------------------------- núcleo portátil
add_library(text_core STATIC
  src/core/change.cpp
  src/core/color.cpp
  src/core/encoding.cpp
  src/core/lineindex.cpp
  src/core/search.cpp
)
target_include_directories(text_core PUBLIC src)
target_compile_options(text_core PRIVATE ${TEXT_CXX_FLAGS})

# ---------------------------------------------------------------- testes
if(TEXT_TESTS)
  enable_testing()
  add_executable(text_tests tests/test_main.cpp tests/test_core.cpp tests/test_text.cpp)
  target_link_libraries(text_tests PRIVATE text_core)
  target_compile_options(text_tests PRIVATE ${TEXT_CXX_FLAGS})
  add_test(NAME nucleo COMMAND text_tests)
endif()

# ---------------------------------------------------------------- programa Windows
if(WIN32)
  add_executable(text WIN32
    src/win/main.cpp
    src/win/file.cpp
    src/win/find.cpp
    src/win/reload.cpp
    src/win/view.cpp
    src/res/text.rc
  )
  target_link_libraries(text PRIVATE text_core user32 gdi32 comctl32 comdlg32 shell32)
  target_compile_options(text PRIVATE ${TEXT_CXX_FLAGS})
  target_compile_definitions(text PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
  if(MSVC)
    # O manifesto vem do .rc; o vinculador não gera outro.
    target_link_options(text PRIVATE /MANIFEST:NO /SUBSYSTEM:WINDOWS
      $<$<NOT:$<CONFIG:Debug>>:/LTCG /OPT:REF /OPT:ICF /NODEFAULTLIB:libucrt.lib ucrt.lib>
      $<$<CONFIG:Debug>:/NODEFAULTLIB:libucrtd.lib ucrtd.lib>)
  else()
    # MinGW: útil para desenvolvimento; o binário de entrega é o do MSVC.
    target_link_options(text PRIVATE -municode -static -s -Wl,--gc-sections)
  endif()
  if(MSVC)  # com MinGW, o libstdc++ estático passa do limite
    add_custom_command(TARGET text POST_BUILD
      COMMAND ${CMAKE_COMMAND} -DEXE=$<TARGET_FILE:text> -DMAX=${TEXT_MAX_EXE_BYTES}
              -P ${CMAKE_SOURCE_DIR}/cmake/check_size.cmake
      VERBATIM)
  endif()

  if(TEXT_TESTS)
    # Abre o text.exe de verdade e confere a recarga pela barra de status.
    add_executable(text_gui_tests tests/test_gui.cpp)
    target_compile_options(text_gui_tests PRIVATE ${TEXT_CXX_FLAGS})
    target_compile_definitions(text_gui_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
    target_include_directories(text_gui_tests PRIVATE src)
    target_link_libraries(text_gui_tests PRIVATE user32 gdi32)
    if(NOT MSVC)
      target_link_options(text_gui_tests PRIVATE -municode -static)
    endif()
    add_test(NAME janela COMMAND text_gui_tests $<TARGET_FILE:text>)
  endif()
endif()
