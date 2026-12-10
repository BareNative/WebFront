// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-09
//
// WebFront — tests/unit
// Role: The messages of the page probe of the startup trace.
// Thread: ui-loop | Alloc: heap-init
// LLM: logic only, no GTK needed

#include <webfront/frontend/StartupTrace.hpp>
#include <webfront/testing/Bdd.hpp>

using namespace webfront::bdd;
using webfront::frontend::detail::parsePageMilestone;

const Scenario startupPageMilestones{"Startup trace reads the milestones a page posts", [] {
                                         then("a known name and an instant make a milestone", [] {
                                             const auto milestone = parsePageMilestone("bridge ready@1765000000123");
                                             require(milestone.has_value());
                                             checkEqual(milestone->name, std::string_view{"bridge ready"});
                                             checkEqual(milestone->epochMilliseconds, 1765000000123LL);
                                         });
                                         then("a page cannot write another line on standard error", [] {
                                             check(!parsePageMilestone("anything else@1"));
                                             check(!parsePageMilestone("bridge ready\n@1"));
                                             check(!parsePageMilestone("bridge ready@1 and more"));
                                             check(!parsePageMilestone("bridge ready@"));
                                             check(!parsePageMilestone("bridge ready@-5"));
                                             check(!parsePageMilestone("bridge ready"));
                                             check(!parsePageMilestone(""));
                                         });
                                     }};
