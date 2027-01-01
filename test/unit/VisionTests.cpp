// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2027-01-01
//
// WebFront — tests/unit
// Role: Checks the detector of the image stream example on the images of its source.
// Thread: thread-safe | Alloc: unrestricted
// LLM: unit test; the page is checked by test/web/VisionExampleTest.cpp

#include "../../examples/image-stream/Detector.hpp"
#include <webfront/testing/Bdd.hpp>

using namespace webfront::bdd;
using imagestream::Source;
using vision::Detection;
using vision::Label;

const Scenario detector{"The vision example finds each object where the image has it", [] {
                            then("the bar and the corner have their exact boxes", [] {
                                const auto found = vision::detect(Source::paint(50).pixels);
                                requireEqual(found.size(), 2u);
                                check(found[0] == Detection{400, 0, 24, vision::height, 1.F, Label::bar});
                                check(found[1] == Detection{0, 0, 32, 32, 1.F, Label::corner});
                            });
                            then("a bar that reaches the edge of the image is cut there", [] {
                                const auto found = vision::detect(Source::paint(119).pixels);
                                requireEqual(found.size(), 2u);
                                check(found[0] == Detection{952, 0, 8, vision::height, 1.F, Label::bar});
                            });
                            then("a bar partly behind the corner has a lower score", [] {
                                const auto found = vision::detect(Source::paint(121).pixels);
                                requireEqual(found.size(), 2u);
                                check(found[0].x == 8);
                                check(found[0].width == 24);
                                check(found[0].y == 32);
                                check(found[0].score == 1.F);
                                const auto cut = vision::detect(Source::paint(122).pixels);
                                requireEqual(cut.size(), 2u);
                                check(cut[0].x == 16);
                                check(cut[0].y == 0);
                                check(cut[0].score > 0.9F);
                                check(cut[0].score < 1.F);
                            });
                            then("an image without objects, or too short, gives nothing", [] {
                                check(vision::detect(std::vector<std::uint8_t>(static_cast<std::size_t>(vision::width) * vision::height * 4, 128)).empty());
                                check(vision::detect({255, 0, 0, 255}).empty());
                            });
                            then("the page receives six numbers for each object", [] {
                                check(vision::pack({
                                          {1, 2, 3, 4, 0.5F, Label::corner}
                                })
                                      == std::vector<float>{1, 2, 3, 4, 0.5F, 1});
                                check(vision::pack({}).empty());
                            });
                        }};
