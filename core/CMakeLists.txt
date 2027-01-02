# version.hpp is generated from the top-level project(VERSION ...) so About,
# update-check, and CPack cannot drift (see PR #34 class of bug).
configure_file(
  ${CMAKE_CURRENT_SOURCE_DIR}/include/zedit/core/version.hpp.in
  ${CMAKE_CURRENT_BINARY_DIR}/generated/zedit/core/version.hpp
  @ONLY
)

add_library(zedit_core STATIC
  src/version.cpp
  src/piece_table.cpp
  src/file_io.cpp
  src/command_line.cpp
  src/motion.cpp
  src/operator.cpp
  src/search.cpp
  src/mode_state_machine.cpp
  src/editor.cpp
  src/treesitter_highlighter.cpp
  src/markdown_highlighter.cpp
  src/languages.cpp
  src/diff.cpp
  src/subprocess.cpp
  src/json_rpc.cpp
  src/lsp.cpp
  src/config.cpp
  src/word_wrap.cpp
  src/update_check.cpp
  src/fuzzy_match.cpp
  src/git_diff.cpp
  src/recovery.cpp
  src/clipboard_text.cpp
  src/clipboard_source.cpp
  src/sha256.cpp
  src/minisign.cpp
  src/update.cpp
  src/update_signing_key.cpp
  src/update_service.cpp
  src/mac_update.cpp
)

target_include_directories(zedit_core PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include
  ${CMAKE_CURRENT_BINARY_DIR}/generated
)

target_link_libraries(zedit_core PRIVATE zedit_warnings)
target_link_libraries(zedit_core PUBLIC tree-sitter)
target_link_libraries(zedit_core PRIVATE tree-sitter-c tree-sitter-cpp tree-sitter-python tree-sitter-markdown tree-sitter-markdown-inline)
target_link_libraries(zedit_core PUBLIC nlohmann_json::nlohmann_json)
target_link_libraries(zedit_core PUBLIC lua)
target_link_libraries(zedit_core PRIVATE monocypher)
find_package(Threads REQUIRED)
target_link_libraries(zedit_core PUBLIC Threads::Threads)
target_compile_features(zedit_core PUBLIC cxx_std_20)
