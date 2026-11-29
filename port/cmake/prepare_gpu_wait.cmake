# Apply the port's idle-wait change to the private build copy only. An SDK
# with a different worker implementation continues to use its own source.
get_filename_component(dir "${OUTPUT}" DIRECTORY)
file(MAKE_DIRECTORY "${dir}")
execute_process(COMMAND patch --batch --silent --no-backup-if-mismatch -r - -o "${OUTPUT}.tmp" "${INPUT}" "${PATCH}"
  RESULT_VARIABLE result OUTPUT_QUIET ERROR_QUIET)
if(NOT "${result}" STREQUAL "0")
  message(STATUS "NieR null GPU preserves the supplied SDK worker")
  file(COPY_FILE "${INPUT}" "${OUTPUT}.tmp")
endif()
file(RENAME "${OUTPUT}.tmp" "${OUTPUT}")
