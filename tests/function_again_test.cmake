# SPDX-License-Identifier: MIT
# An emission made again from its file of programs is the same, byte by byte. So a
# check with another cost is a check of the same functions.
file(READ "${FROM}/${PREFIX}.json" about)
string(JSON limit GET "${about}" path_limit)
file(REMOVE_RECURSE "${TO}")
execute_process(COMMAND "${EMITTER}" --again "${FROM}/${PREFIX}.programs" ${PREFIX} "${TO}" --longest-path ${limit}
    OUTPUT_QUIET COMMAND_ERROR_IS_FATAL ANY)
file(GLOB names RELATIVE "${TO}" "${TO}/*")
list(LENGTH names count)
if(count LESS 5)
    message(FATAL_ERROR "only ${count} files")
endif()
foreach(name ${names})
    execute_process(COMMAND "${CMAKE_COMMAND}" -E compare_files "${FROM}/${name}" "${TO}/${name}" COMMAND_ERROR_IS_FATAL ANY)
endforeach()
