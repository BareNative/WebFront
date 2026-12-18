# Runs one short campaign of the presentation bench (docs/PRESENTATION_MEASURE.md) and checks its result files: every mode
# has a summary and a trace, the campaign file names its format, and no displayed rate is claimed by a trace of submissions.
file(REMOVE_RECURSE "${OUTPUT}")
execute_process(COMMAND "${BENCH}" --warmup 0.1 --seconds 0.4 --repeat 2 --rate 120 --output "${OUTPUT}"
    RESULT_VARIABLE status OUTPUT_VARIABLE text ERROR_VARIABLE errors)
if(NOT status EQUAL 0)
    message(FATAL_ERROR "the bench failed (${status}): ${errors}${text}")
endif()
foreach(mode engine-only panel static-hud animated-hud)
    foreach(repetition 1 2)
        foreach(extension csv json)
            if(NOT EXISTS "${OUTPUT}/${mode}-${repetition}.${extension}")
                message(FATAL_ERROR "missing ${mode}-${repetition}.${extension}")
            endif()
        endforeach()
    endforeach()
endforeach()
file(READ "${OUTPUT}/campaign.json" campaign)
if(NOT campaign MATCHES "\"format\":\"webfront.presentation-campaign.v1\"")
    message(FATAL_ERROR "campaign.json does not name its format")
endif()
if(campaign MATCHES "\"displayedHz\":[0-9]")
    message(FATAL_ERROR "a trace of simulated presentations claimed a displayed rate")
endif()
if(NOT campaign MATCHES "displayed rate: no stamp observes the display")
    message(FATAL_ERROR "the summary does not say that the displayed rate is unavailable")
endif()
file(STRINGS "${OUTPUT}/panel-1.csv" lines)
list(LENGTH lines count)
if(count LESS 5)
    message(FATAL_ERROR "the trace of the panel mode has no frames")
endif()

# An invalid value or an unwritable destination is a failure that automation sees, not a campaign that looks complete.
foreach(bad IN ITEMS "--rate;nan" "--seconds;inf" "--load;8x" "--repeat;1000000000000")
    execute_process(COMMAND "${BENCH}" ${bad} RESULT_VARIABLE rejected OUTPUT_QUIET ERROR_QUIET)
    if(rejected EQUAL 0)
        message(FATAL_ERROR "the bench accepted ${bad}")
    endif()
endforeach()
file(WRITE "${OUTPUT}/not-a-directory" "a file where the output directory is asked")
execute_process(COMMAND "${BENCH}" --warmup 0 --seconds 0.2 --repeat 1 --mode panel --output "${OUTPUT}/not-a-directory"
    RESULT_VARIABLE unwritable OUTPUT_QUIET ERROR_QUIET)
if(unwritable EQUAL 0)
    message(FATAL_ERROR "the bench succeeded with an output directory that is a file")
endif()

# The stall that --block-js asks for runs at the middle of the window even when the page has no telemetry to wake it (static-hud sends
# one message), and the campaign says that it ran; the clock and the unmeasured missed intervals are in the export.
execute_process(COMMAND "${BENCH}" --warmup 0 --seconds 3 --repeat 1 --mode static-hud --block-js --output "${OUTPUT}/stalled"
    RESULT_VARIABLE stalledStatus OUTPUT_QUIET ERROR_VARIABLE stalledError)
if(NOT stalledStatus EQUAL 0)
    message(FATAL_ERROR "the --block-js campaign failed: ${stalledError}")
endif()
file(READ "${OUTPUT}/stalled/campaign.json" stalled)
if(NOT stalled MATCHES "\"scriptStalled\":true")
    message(FATAL_ERROR "the campaign does not say that the stall ran")
endif()
if(NOT stalled MATCHES "\"clock\":\"std::chrono::steady_clock\"")
    message(FATAL_ERROR "the campaign does not name the clock of its stamps")
endif()

# The stall also runs with no telemetry at all (engine-only): arming the page wakes it.
execute_process(COMMAND "${BENCH}" --warmup 0.1 --seconds 3 --repeat 1 --mode engine-only --block-js --output "${OUTPUT}/stalled-silent"
    RESULT_VARIABLE silentStatus OUTPUT_QUIET ERROR_VARIABLE silentError)
if(NOT silentStatus EQUAL 0)
    message(FATAL_ERROR "the --block-js campaign of a page without telemetry failed: ${silentError}")
endif()
