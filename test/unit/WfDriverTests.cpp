// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-10-24
//
// WebFront — tests/unit
// Role: The options, usage errors and time-limit diagnostics of the non-interactive wf driver.
// Thread: worker-safe | Alloc: heap-init
// LLM: pins test/driver/WfDriver.hpp parsing

#include "../driver/WfDriver.hpp"
#include <webfront/testing/Bdd.hpp>

#include <atomic>
#include <sstream>

using namespace webfront::bdd;

namespace {
webfront::testdriver::Options parseDriver(const std::vector<std::string>& extra) {
    std::vector<std::string> arguments{"webfront-wf", "--project", "project", "--environment", "environment.tgz", "--integrity", "sha512-test"};
    arguments.insert(arguments.end(), extra.begin(), extra.end());
    std::vector<char*> argv;
    for (auto& argument : arguments)
        argv.push_back(argument.data());
    return webfront::testdriver::parse(static_cast<int>(argv.size()), argv.data());
}
}  // namespace

const Scenario usageBeforeEngine{"A missing project directory is a usage error that main reports before an engine starts", [] {
                                     given("an options structure naming a directory that does not exist, and one naming a directory that does", [&] {
                                         webfront::testdriver::Options missing = parseDriver({"list"});
                                         missing.project                       = std::filesystem::temp_directory_path() / "webfront-no-such-project-628";
                                         webfront::testdriver::Options present = parseDriver({"list"});
                                         present.project                       = std::filesystem::temp_directory_path();
                                         then("only the missing one is refused, with a usage error", [&] {
                                             requireThrows<webfront::testdriver::UsageError>([&] {
                                                 webfront::testdriver::requireProject(missing);
                                             });
                                             requireNothrow([&] {
                                                 webfront::testdriver::requireProject(present);
                                             });
                                         });
                                     });
                                 }};

const Scenario buildOptions{"A build tells the driver where to write what the commands read and generate", [] {
                                then("both paths are options of the driver, before the command", [&] {
                                    const auto options = parseDriver(
                                        {"--inputs", "inputs.txt", "--output-dir", "generated", "--", "restore", "--then", "embed", "ViewerUI"});
                                    require(options.inputs == std::filesystem::path{"inputs.txt"});
                                    require(options.outputDirectory == std::filesystem::path{"generated"});
                                    require(webfront::testdriver::splitCommands(options.command)
                                            == std::vector<std::vector<std::string>>{
                                                {"restore"},
                                                {"embed", "ViewerUI"}
                                    });
                                });
                            }};

const Scenario browserTest{"Browser test diagnostics retain HTTP failures without filling the transcript with bridge traffic", [] {
                               std::ostringstream output;
                               auto*              previous = std::clog.rdbuf(output.rdbuf());
                               const auto         sink     = webfront::testdriver::logRequests();
                               webfront::log::info("Received request GET on /scripts.js");
                               webfront::log::info("  responding http 404");
                               webfront::log::info("onMessage(binary): bridge traffic");
                               webfront::log::warn("HTTP asset request failed: denied");
                               webfront::log::warn("File response ended its response early: short read");
                               webfront::log::warn("WebSocket disconnected unexpectedly");
                               webfront::log::removeSinks(sink);
                               std::clog.rdbuf(previous);
                               webfront::log::setLogLevel(webfront::log::Disabled);
                               then("the resource, status and failures remain, but ordinary bridge messages do not", [&] {
                                   check(output.str().find("GET on /scripts.js") != std::string::npos);
                                   check(output.str().find("responding http 404") != std::string::npos);
                                   check(output.str().find("request failed: denied") != std::string::npos);
                                   check(output.str().find("response early: short read") != std::string::npos);
                                   check(output.str().find("WebSocket disconnected unexpectedly") != std::string::npos);
                                   check(output.str().find("bridge traffic") == std::string::npos);
                               });
                           }};

const Scenario driverRepeats{"The driver repeats its close request until the window has closed", [] {
                                 using namespace std::chrono_literals;
                                 using webfront::testdriver::closeUntilShown;
                                 std::stop_source shown;
                                 std::atomic<int> requests = 0;
                                 given("a window that only exists after a few requests reached nothing", [&] {
                                     const auto requestClose = [&] {
                                         // The third request finds the window; show() then returns.
                                         if (++requests < 3)
                                             return false;
                                         shown.request_stop();
                                         return true;
                                     };
                                     then("the request is repeated until show() returns", [&] {
                                         require(closeUntilShown(shown.get_token(), requestClose, 1h));
                                         require(requests == 3);
                                     });
                                 });
                                 given("a window that never closes", [&] {
                                     then("the driver gives up after its patience", [&] {
                                         require(!(closeUntilShown(
                                             shown.get_token(),
                                             [&] {
                                                 ++requests;
                                                 return true;
                                             },
                                             30ms)));
                                         require(requests >= 1);
                                     });
                                 });
                             }};

const Scenario driverWindowLeftOpen{
    "A window that does not close is reported with what the close reached",
    [] {
        using namespace std::chrono_literals;
        using webfront::frontend::detail::CloseStage;
        using webfront::frontend::detail::CloseTrace;
        CloseTrace                          trace;
        const auto                          asked = std::chrono::steady_clock::now();
        webfront::testdriver::CloseAttempts attempts;
        given("a close that was posted twice and never received", [&] {
            require(attempts.note(true));
            require(attempts.note(true));
            require(!attempts.note(false));
            trace.note(CloseStage::posted);
            trace.note(CloseStage::posted);
            const auto report = webfront::testdriver::closeFailureReport(true, 0, {}, attempts, 10s, trace.describe(asked));
            then("the report says so, with the command's status", [&] {
                require(report.find("did not close within 10 s") != std::string::npos);
                require(report.find("exit status 73") != std::string::npos);
                require(report.find("command had ended with status 0") != std::string::npos);
                require(report.find("Close requests: 3, handed to the interface loop: 2, the last one refused") != std::string::npos);
                require(report.find("close message posted at ") != std::string::npos);
                require(report.find("(2 times)") != std::string::npos);
                require(report.find("close message received") == std::string::npos);
            });
        });
        given("a command without a result and a frontend that noted nothing", [&] {
            trace.reset();
            const auto report = webfront::testdriver::closeFailureReport(false, 71, "The time limit of the driver elapsed", {}, 10s, trace.describe(asked));
            then("both are said", [&] {
                require(report.find("no result: The time limit of the driver elapsed") != std::string::npos);
                require(report.find("no close stage was reached") != std::string::npos);
                require(trace.times(CloseStage::posted) == 0U);
            });
        });
    }};

const Scenario driverShutdownStalled{
    "A shutdown that does not end is reported with the result of the command",
    [] {
        using namespace std::chrono_literals;
        then("the report names the status of the driver and that of the command", [] {
            const auto report = webfront::testdriver::shutdownFailureReport(true, 0, {}, 20s);
            require(report.find("did not shut down within 20 s") != std::string::npos);
            require(report.find("status 74") != std::string::npos);
            require(report.find("command had ended with status 0") != std::string::npos);
        });
        then("a command without a result says why", [] {
            const auto report = webfront::testdriver::shutdownFailureReport(false, 71, "The time limit of the driver elapsed", 20s);
            require(report.find("no result: The time limit of the driver elapsed") != std::string::npos);
        });
        then("only the end of the shutdown stops the wait", [] {
            std::stop_source done;
            require(!webfront::testdriver::endedWithin(done.get_token(), 1ms));
            done.request_stop();
            require(webfront::testdriver::endedWithin(done.get_token(), 1h));
        });
    }};

const Scenario pageEnd{"The page's end releases the driver's close without a time limit", [] {
                           using namespace std::chrono_literals;
                           webfront::testdriver::DriverDeadline deadline{1h};
                           std::stop_source                     shown;
                           std::jthread                         page([&] {
                               deadline.finish();
                           });
                           require(!deadline.expired(shown.get_token()));
                           require(!shown.stop_requested());
                       }};

const Scenario driverWebView2{
    "Driver WebView2 profiles isolate environments served at identical URLs",
    [] {
        using namespace webfront;
        static_assert(
            std::is_same_v<testdriver::DriverFrontend<frontend::WebView2Frontend>, frontend::WebView2FrontendWithOptions<testdriver::DriverWebView2Options>>);
        static_assert(std::is_same_v<testdriver::DriverFrontend<frontend::CEFFrontend>, testdriver::DriverCEFFrontend>);
        const auto first  = testdriver::DriverWebView2Options::get("first-session");
        const auto second = testdriver::DriverWebView2Options::get("second-session");
        require(first.userDataFolder == std::filesystem::path("first-session"));
        require(second.userDataFolder != first.userDataFolder);
        require(testdriver::DriverWebView2Options::get(static_cast<const char*>(nullptr)).userDataFolder.empty());
        require(testdriver::DriverWebView2Options::get("").userDataFolder.empty());
        // #720: the automation client's profiles live under a directory whose name holds characters outside the ANSI
        // code page on Windows; the profile read from the environment keeps them.
        const std::filesystem::path unicode{u8"wf-profile- &%!^ \u96ea /webview2"};
#ifdef _WIN32
        require(_wputenv_s(L"WEBFRONT_TEST_WEBVIEW2_PROFILE", unicode.c_str()) == 0);
#else
        require(::setenv("WEBFRONT_TEST_WEBVIEW2_PROFILE", unicode.c_str(), 1) == 0);
#endif
        const auto read = testdriver::DriverWebView2Options::get().userDataFolder;
#ifdef _WIN32
        (void)_wputenv_s(L"WEBFRONT_TEST_WEBVIEW2_PROFILE", L"");
#else
        (void)::unsetenv("WEBFRONT_TEST_WEBVIEW2_PROFILE");
#endif
        require(read == unicode);
        require(testdriver::DriverWebView2Options::get(L"profile").userDataFolder == std::filesystem::path(L"profile"));
    }};

const Scenario singleCommand{"A single-command watchdog has a separate budget after bootstrap", [] {
                                 using namespace std::chrono_literals;
                                 given("an overall deadline and a shorter command limit", [&] {
                                     const auto options = parseDriver({"--timeout", "100", "--command-timeout", "4", "--", "run", "sleep"});
                                     then("both limits survive argument parsing independently", [&] {
                                         require(options.timeout == 100s);
                                         require(options.commandTimeout == 4s);
                                         require(options.command == std::vector<std::string>{"run", "sleep"});
                                     });
                                 });
                                 given("no separate command limit", [&] {
                                     require(!parseDriver({"list"}).commandTimeout);
                                 });
                                 given("invalid or ambiguous limits", [&] {
                                     requireThrows<webfront::testdriver::UsageError>([&] {
                                         parseDriver({"--command-timeout", "0", "list"});
                                     });
                                     requireThrows<webfront::testdriver::UsageError>([&] {
                                         parseDriver({"--command-timeout", "bad", "list"});
                                     });
                                 });
                                 given("an option whose value is refused", [&] {
                                     const auto refusal = [](const std::vector<std::string>& line) -> std::string {
                                         try {
                                             parseDriver(line);
                                         } catch (const webfront::testdriver::UsageError& error) {
                                             return error.what();
                                         }
                                         return {};
                                     };
                                     then("the usage error names the option, before any engine starts", [&] {
                                         requireEqual(refusal({"--timeout", "abc", "list"}), std::string{"--timeout expects whole seconds"});
                                         require(refusal({"--manifest-dir", "../outside", "list"}).starts_with("--manifest-dir expects a relative"));
                                     });
                                 });
                             }};

const Scenario severalCommands{"The driver splits the commands of one session", [] {
                                   using Commands = std::vector<std::vector<std::string>>;
                                   using namespace webfront::testdriver;
                                   require(splitCommands(parseDriver({
                                                                         "--",
                                                                         "init",
                                                                         "--then",
                                                                         "install",
                                                                         "a@1",
                                                                         "--then",
                                                                         "test"
                                   })
                                                             .command)
                                           == Commands{{"init"}, {"install", "a@1"}, {"test"}});
                                   require(splitCommands(parseDriver({"list"}).command) == Commands{{"list"}});
                                   requireEqual(jsonArrays(Commands{
                                                    {"run", "\"a\""},
                                                    {"test"}
                                   }),
                                                std::string{R"([["run","\"a\""],["test"]])"});
                                   for (const auto& words : std::vector<std::vector<std::string>>{
                                            {"--then", "test"},
                                            {"init", "--then"},
                                            {"a", "--then", "--then", "b"}
                                   })
                                       requireThrows<UsageError>([&] {
                                           auto line = words;
                                           line.insert(line.begin(), "--");
                                           parseDriver(line);
                                       });
                               }};

const Scenario driverWatchdog{"The driver watchdog keeps a native command limit inside the overall budget", [] {
                                  using namespace std::chrono_literals;
                                  using webfront::testdriver::DriverDeadline;
                                  DriverDeadline deadline{1h};
                                  deadline.beginCase(1ms);
                                  std::stop_source fallback;
                                  std::jthread     cancelIfBroken([&](std::stop_token stop) {
                                      std::mutex                  mutex;
                                      std::condition_variable_any wake;
                                      std::unique_lock            lock{mutex};
                                      if (!wake.wait_for(lock,
                                                         stop,
                                                         10s,
                                                         [] {
                                                             return false;
                                                         })
                                          && !stop.stop_requested())
                                          fallback.request_stop();
                                  });
                                  require(deadline.expired(fallback.get_token()));
                                  // Starting a command never extends an already expiring overall limit.
                                  DriverDeadline overall{1ms};
                                  overall.beginCase(1h);
                                  require(overall.expired(fallback.get_token()));
                                  cancelIfBroken.request_stop();
                                  deadline.endCase();
                                  std::stop_source cancelled;
                                  cancelled.request_stop();
                                  require(!deadline.expired(cancelled.get_token()));
                              }};

const Scenario driverStage{"The driver's time limit names the stage that wf test reached", [] {
                               using webfront::testdriver::Outcome;
                               const auto failureOf = [](const Outcome& outcome) {
                                   std::string text;
                                   outcome.inspect([&](bool, int, bool, const std::string&, const std::string& failure) {
                                       text = failure;
                                   });
                                   return text;
                               };
                               given("a command that reported no stage", [&] {
                                   Outcome outcome;
                                   outcome.timedOut();
                                   requireEqual(failureOf(outcome), std::string{"The time limit of the driver elapsed"});
                               });
                               given("a wf test run in a spec when the limit elapses", [&] {
                                   Outcome outcome;
                                   outcome.stage("stage: between specs, 2 specs done, in suite arithmetic");
                                   outcome.stage("stage: specs running, 2 specs done, in arithmetic hangs");
                                   outcome.timedOut();
                                   then("the failure names the last stage", [&] {
                                       requireEqual(failureOf(outcome),
                                                    std::string{"The time limit of the driver elapsed (wf test stage: specs running, 2 specs "
                                                                "done, in arithmetic hangs)"});
                                   });
                                   then("a stage arriving after the outcome changes nothing", [&] {
                                       outcome.stage("stage: between specs, 3 specs done");
                                       outcome.timedOut();
                                       requireEqual(failureOf(outcome),
                                                    std::string{"The time limit of the driver elapsed (wf test stage: specs running, 2 specs "
                                                                "done, in arithmetic hangs)"});
                                   });
                               });
                               given("a command that reported its result first", [&] {
                                   Outcome outcome;
                                   outcome.stage("stage: specs running, 0 specs done, in arithmetic adds");
                                   outcome.result(0, "{}");
                                   outcome.timedOut();
                                   requireEqual(failureOf(outcome), std::string{});
                               });
                           }};
