# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
# The test pocket_reference_declarations: the program writes its control
# declarations (--declarations) and they must be the committed ones,
# themes/pocket_reference/controls.decl, which a program baking the theme
# package reads. On a difference, copy WRITTEN over EXPECTED and commit it.
#   cmake -DPROGRAM=<PocketReference> -DEXPECTED=<controls.decl> -DWRITTEN=<file> -P compare_declarations.cmake
execute_process(COMMAND "${PROGRAM}" --declarations "${WRITTEN}" RESULT_VARIABLE status)
if(NOT status EQUAL 0)
  message(FATAL_ERROR "${PROGRAM} --declarations failed (${status})")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -E compare_files "${WRITTEN}" "${EXPECTED}" RESULT_VARIABLE differ)
if(NOT differ EQUAL 0)
  message(FATAL_ERROR "${EXPECTED} is not the program's control declarations; ${WRITTEN} is")
endif()
