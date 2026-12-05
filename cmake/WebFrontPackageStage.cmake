# Run while the installer's tree is staged: signs the executable (or the bundle) with the command of
# webfront_package(SIGN_COMMAND). A failure stops the packaging: an unsigned installer is never produced silently.
message(STATUS "Signing ${WEBFRONT_SIGN_PATH}")
execute_process(COMMAND ${WEBFRONT_SIGN_COMMAND} "${WEBFRONT_SIGN_PATH}" RESULT_VARIABLE webfront_sign_result)
if(NOT webfront_sign_result EQUAL 0)
    message(FATAL_ERROR "The signing command failed (${webfront_sign_result})")
endif()
