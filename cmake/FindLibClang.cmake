# Localise libclang (API C) et fournit la cible LibClang::LibClang.
#
# Indice facultatif : -DLLVM_ROOT=<dossier d'installation de LLVM>.

set(_llvm_hints ${LLVM_ROOT} $ENV{LLVM_ROOT})
file(GLOB _llvm_versions /usr/lib/llvm-*)
list(SORT _llvm_versions COMPARE NATURAL ORDER DESCENDING)
list(APPEND _llvm_hints ${_llvm_versions} "$ENV{ProgramFiles}/LLVM" /opt/homebrew/opt/llvm
     /usr/local/opt/llvm)

find_path(LibClang_INCLUDE_DIR clang-c/Index.h HINTS ${_llvm_hints} PATH_SUFFIXES include)
find_library(LibClang_LIBRARY NAMES clang libclang HINTS ${_llvm_hints} PATH_SUFFIXES lib)
find_program(LibClang_EXECUTABLE clang HINTS ${_llvm_hints} PATH_SUFFIXES bin)

if(LibClang_EXECUTABLE)
  execute_process(
    COMMAND "${LibClang_EXECUTABLE}" -print-resource-dir
    OUTPUT_VARIABLE LibClang_RESOURCE_DIR
    OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  file(TO_CMAKE_PATH "${LibClang_RESOURCE_DIR}" LibClang_RESOURCE_DIR)
endif()

# clang_getCursorBinaryOperatorKind est apparu avec LLVM 17 (CINDEX 0.64).
if(LibClang_INCLUDE_DIR)
  file(STRINGS "${LibClang_INCLUDE_DIR}/clang-c/Index.h" _minor
       REGEX "^#define CINDEX_VERSION_MINOR")
  string(REGEX MATCH "[0-9]+" LibClang_CINDEX_MINOR "${_minor}")
  set(LibClang_VERSION "0.${LibClang_CINDEX_MINOR}")
endif()

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(
  LibClang
  REQUIRED_VARS LibClang_LIBRARY LibClang_INCLUDE_DIR
  VERSION_VAR LibClang_VERSION)

if(LibClang_FOUND AND NOT TARGET LibClang::LibClang)
  add_library(LibClang::LibClang SHARED IMPORTED)
  target_include_directories(LibClang::LibClang SYSTEM INTERFACE "${LibClang_INCLUDE_DIR}")
  if(WIN32)
    get_filename_component(_llvm_lib "${LibClang_LIBRARY}" DIRECTORY)
    set_target_properties(
      LibClang::LibClang PROPERTIES IMPORTED_IMPLIB "${LibClang_LIBRARY}"
                                    IMPORTED_LOCATION "${_llvm_lib}/../bin/libclang.dll")
  else()
    set_target_properties(LibClang::LibClang PROPERTIES IMPORTED_LOCATION "${LibClang_LIBRARY}")
  endif()
endif()
