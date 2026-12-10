# Runs a command and checks its exact exit code, and optionally regular
# expressions on its stdout and stderr. ctest by itself only tells zero from
# non-zero, and PASS_REGULAR_EXPRESSION ignores the exit code entirely.
#
#   cmake -DCOMMAND=<program> -DARGS=<arguments separated by |>
#         -DEXPECT_EXIT=<code> [-DSTDOUT_MATCHES=<regex>] [-DSTDERR_MATCHES=<regex>]
#         -P expect_exit.cmake
#
# Arguments are separated by | because ; would be split by add_test.

if(NOT DEFINED COMMAND OR NOT DEFINED EXPECT_EXIT)
  message(FATAL_ERROR "expect_exit.cmake needs -DCOMMAND and -DEXPECT_EXIT")
endif()

set(args "")
if(DEFINED ARGS AND NOT ARGS STREQUAL "")
  string(REPLACE "|" ";" args "${ARGS}")
endif()

execute_process(
  COMMAND "${COMMAND}" ${args}
  RESULT_VARIABLE code
  OUTPUT_VARIABLE out
  ERROR_VARIABLE err
)

message("--- stdout ---\n${out}--- stderr ---\n${err}--- exit ${code} ---")

if(NOT code STREQUAL "${EXPECT_EXIT}")
  message(FATAL_ERROR "expected exit code ${EXPECT_EXIT}, got ${code}")
endif()
if(DEFINED STDOUT_MATCHES AND NOT out MATCHES "${STDOUT_MATCHES}")
  message(FATAL_ERROR "stdout does not match: ${STDOUT_MATCHES}")
endif()
if(DEFINED STDERR_MATCHES AND NOT err MATCHES "${STDERR_MATCHES}")
  message(FATAL_ERROR "stderr does not match: ${STDERR_MATCHES}")
endif()
