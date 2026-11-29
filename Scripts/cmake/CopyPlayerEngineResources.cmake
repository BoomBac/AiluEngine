# Project templates belong to the Editor creation workflow, not the Player runtime resource tree.
if(NOT IS_DIRECTORY "${source}" OR destination STREQUAL "")
    message(FATAL_ERROR "Player Engine resource source and destination are required")
endif()
file(MAKE_DIRECTORY "${destination}")
file(COPY "${source}/" DESTINATION "${destination}" PATTERN "ProjTemplate" EXCLUDE)
