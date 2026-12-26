// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-23
//
// WebFront — test/unit
// Role: The file of the preferences service: what it keeps, refuses and finds again, without a window.
// Thread: thread-safe | Alloc: unrestricted
// LLM: the service is driven from a page in test/web (preferences.html, the `preferences` lifecycle case)

#include "TemporaryDirectory.hpp"
#include <webfront/services/preferences/PreferencesService.hpp>
#include <webfront/testing/Bdd.hpp>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace webfront::bdd;
using webfront::services::PreferenceFailure;
using webfront::services::PreferenceStore;

namespace {
std::string contentOf(const std::filesystem::path& file) {
    std::ifstream input(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}
void write(const std::filesystem::path& file, std::string_view text) {
    std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
}
}  // namespace

const Scenario preferencesKept{"preferences are found again by the next session", {"preferences"}, [] {
                                   webfront::test::TemporaryDirectory directory;
                                   const auto                         file = PreferenceStore::fileOf("bench", directory.path() / "state");
                                   require(file.has_value());
                                   check(file->filename() == "bench.preferences.json");
                                   const std::string text = "two\nlines \xC3\xA9t\xC3\xA9 \xF0\x9F\x94\xA7 \"quoted\" \\ \x01";
                                   {
                                       PreferenceStore store(file);
                                       check(store.all().empty());
                                       check(!store.get("theme"));
                                       // Nothing is written before the first change, not even the folder.
                                       check(!std::filesystem::exists(file->parent_path()));
                                       require(store.set("theme", "\"dark\"").has_value());
                                       require(store.set("th\xC3\xA8me", text).has_value());
                                       require(store.set("empty", "").has_value());
                                       checkEqual(store.get("theme").value_or(""), std::string("\"dark\""));
                                   }
                                   {
                                       PreferenceStore next(file);
                                       requireEqual(next.all().size(), std::size_t{3});
                                       checkEqual(next.get("theme").value_or(""), std::string("\"dark\""));
                                       checkEqual(next.get("th\xC3\xA8me").value_or(""), text);
                                       check(next.get("empty") == std::string{});
                                       require(next.remove("theme").has_value());
                                       require(next.remove("absent").has_value());
                                       check(!next.get("theme"));
                                   }
                                   {
                                       PreferenceStore last(file);
                                       requireEqual(last.all().size(), std::size_t{2});
                                       require(last.clear().has_value());
                                   }
                                   check(PreferenceStore(file).all().empty());
                                   checkEqual(contentOf(*file), std::string("{}\n"));
                                   // No file is left beside the one that is kept.
                                   checkEqual(std::distance(std::filesystem::directory_iterator(file->parent_path()), std::filesystem::directory_iterator{}),
                                              std::ptrdiff_t{1});
                               }};

const Scenario preferencesRefused{
    "what the preferences do not keep",
    {"preferences"},
    [] {
        webfront::test::TemporaryDirectory directory;
        PreferenceStore                    store(PreferenceStore::fileOf("bench", directory.path()));
        // A key is one line of 1 to 128 bytes of well-formed UTF-8; a value is well-formed UTF-8.
        for (const auto& key :
             {std::string{}, std::string("two\nlines"), std::string("a\tb"), std::string("\xC3"), std::string(PreferenceStore::maximumKeySize + 1, 'k')})
            check(store.set(key, "1").error() == PreferenceFailure::invalid);
        check(store.set(std::string(PreferenceStore::maximumKeySize, 'k'), "1").has_value());
        for (const auto* value : {"\x80", "\xC0\xAF", "\xED\xA0\x80", "\xF4\x90\x80\x80", "cut \xE2\x82"})
            check(store.set("value", value).error() == PreferenceFailure::invalid);
        check(store.set("value", std::string_view("nul\0inside", 10)).has_value());
        // The size of one value, then of all of them, then the number of keys.
        check(store.set("large", std::string(PreferenceStore::maximumValueSize + 1, 'x')).error() == PreferenceFailure::full);
        require(store.clear().has_value());
        const std::string largest(PreferenceStore::maximumValueSize, 'x');
        std::size_t       kept = 0;
        while (store.set("large" + std::to_string(kept), largest).has_value())
            ++kept;
        checkEqual(kept, PreferenceStore::maximumTotalSize / (PreferenceStore::maximumValueSize + 7));
        check(store.set("one-more", largest).error() == PreferenceFailure::full);
        // A value that takes the place of another counts once.
        check(store.set("large0", largest).has_value());
        check(store.set("large0", std::string(PreferenceStore::maximumValueSize, 'y')).has_value());
        // The number of keys, from a file that has room for one more: each change rewrites the whole file, so filling it key by
        // key takes minutes under GCC 13's address sanitizer on arm64.
        PreferenceStore::Values almostFull;
        for (std::size_t index = 0; index + 1 < PreferenceStore::maximumEntries; ++index)
            almostFull.emplace("key" + std::to_string(index), "1");
        const auto crowdedFile = PreferenceStore::fileOf("crowded", directory.path());
        require(crowdedFile.has_value());
        write(*crowdedFile, PreferenceStore::encode(almostFull));
        PreferenceStore crowded(crowdedFile);
        requireEqual(crowded.all().size(), PreferenceStore::maximumEntries - 1);
        check(crowded.set("last", "1").has_value());
        check(crowded.set("one-more", "1").error() == PreferenceFailure::full);
        check(crowded.set("key0", "2").has_value());
        // What is refused leaves what was kept.
        checkEqual(PreferenceStore(crowdedFile).all().size(), PreferenceStore::maximumEntries);
    }};

const Scenario preferencesText{"what stands for itself and what is escaped in the file of the preferences", {"preferences"}, [] {
                                   // An escape at the start, at the end, alone, beside another one, and between two runs of ordinary characters.
                                   for (const auto* value :
                                        {"", "plain", "\"", "\"start", "end\\", "a\"b", "a\n\tb", "\"\"", "\xC3\xA9\x01\xF0\x9F\x94\xA7", "\x7F/"}) {
                                       const PreferenceStore::Values kept{
                                           {"key", value}
                                       };
                                       check(PreferenceStore::decode(PreferenceStore::encode(kept)) == kept);
                                   }
                                   checkEqual(PreferenceStore::encode({
                                                  {"key",
                                                   "a\"b\\\x1F"
                                                   "c"}
                                   }),
                                              std::string("{\n\"key\":\"a\\\"b\\\\\\u001fc\"\n}\n"));
                                   // A run of ordinary characters that the text ends, or that a control character cuts, is refused.
                                   check(!PreferenceStore::decode("{\"key\":\"never closed"));
                                   check(!PreferenceStore::decode("{\"key\":\"cut\nhere\"}"));
                               }};

const Scenario preferencesFile{
    "the file of the preferences",
    {"preferences"},
    [] {
        webfront::test::TemporaryDirectory directory;
        // A name that could leave the folder, or none, names no file: nothing is kept.
        for (const auto* name : {"", ".hidden", "a/b", "a\\b", "..", "name with space"})
            check(!PreferenceStore::fileOf(name, directory.path()));
        PreferenceStore nowhere(std::nullopt);
        check(nowhere.set("theme", "1").error() == PreferenceFailure::unavailable);
        check(nowhere.all().empty());
        check(nowhere.remove("theme").has_value());

        const auto file = PreferenceStore::fileOf("bench", directory.path());
        require(file.has_value());
        // What is not an object of strings within the limits reads as nothing, and the first change replaces it.
        for (const auto* unreadable :
             {"", "not json", "[]", "{\"a\":1}", "{\"a\":\"1\",\"a\":\"2\"}", "{\"\":\"1\"}", "{\"a\":\"1\"} trailing", "{\"two\\nlines\":\"1\"}"}) {
            write(*file, unreadable);
            check(PreferenceStore(file).all().empty());
        }
        write(*file, "not json");
        {
            PreferenceStore store(file);
            require(store.set("theme", "\"dark\"").has_value());
        }
        checkEqual(contentOf(*file), std::string("{\n\"theme\":\"\\\"dark\\\"\"\n}\n"));
        // A file another program wrote by hand, with spaces and escapes.
        write(*file, " { \"layout\" : \"{\\\"columns\\\":[240]}\" ,\n \"th\\u00e8me\" : \"nuit \\ud83c\\udf19\" } ");
        const auto kept = PreferenceStore(file).all();
        requireEqual(kept.size(), std::size_t{2});
        checkEqual(kept.at("layout"), std::string("{\"columns\":[240]}"));
        checkEqual(kept.at("th\xC3\xA8me"), std::string("nuit \xF0\x9F\x8C\x99"));
        check(PreferenceStore::decode(PreferenceStore::encode(kept)) == kept);

        // A file that cannot be written leaves the preferences as they were.
        const auto blocked = directory.path() / "blocked";
        write(blocked, "a file where a folder is needed");
        PreferenceStore stuck(PreferenceStore::fileOf("bench", blocked));
        check(stuck.set("theme", "1").error() == PreferenceFailure::failed);
        check(!stuck.get("theme"));

        // A file named without a folder is kept in the current one.
        {
            const auto before = std::filesystem::current_path();
            struct Back {
                std::filesystem::path path;
                ~Back() {
                    std::error_code ignored;
                    std::filesystem::current_path(path, ignored);
                }
            } back{before};
            std::filesystem::create_directory(directory.path() / "here");
            std::filesystem::current_path(directory.path() / "here");
            PreferenceStore local(std::filesystem::path("local.json"));
            check(local.set("theme", "1").has_value());
            check(PreferenceStore(std::filesystem::path("local.json")).get("theme") == std::string("1"));
        }

        // Two stores of one file, as two processes: each writes beside the file under a name of its own, so the file
        // always holds what one of them wrote whole. A system may refuse one of two simultaneous replacements: that
        // change then answers `failed` and is not kept.
        PreferenceStore  one(file), other(file);
        std::atomic<int> written{0};
        std::thread      writer([&] {
            for (int round = 0; round < 200; ++round)
                written += other.set("other", std::to_string(round)).has_value() ? 1 : 0;
        });
        int              ownWrites = 0;
        for (int round = 0; round < 200; ++round)
            ownWrites += one.set("one", std::to_string(round)).has_value() ? 1 : 0;
        writer.join();
        check(ownWrites > 0 && written > 0);
        check(PreferenceStore::decode(contentOf(*file)).has_value());
        // The file, `blocked` and `here`: nothing else is left in the folder.
        checkEqual(std::distance(std::filesystem::directory_iterator(directory.path()), std::filesystem::directory_iterator{}), std::ptrdiff_t{3});
    }};

const Scenario preferencesTold{"every change of the preferences is told to who subscribed", {"preferences"}, [] {
                                   using webfront::services::PreferenceChange;
                                   webfront::test::TemporaryDirectory directory;
                                   PreferenceStore                    store(PreferenceStore::fileOf("bench", directory.path()));
                                   std::vector<std::string>           told;
                                   const auto                         record = [&told](const PreferenceChange& change) {
                                       told.push_back(std::to_string(change.revision) + " " + change.key + "=" + change.value.value_or("(removed)"));
                                   };
                                   using Lines = std::vector<std::string>;
                                   check(store.set("before", "0").value() == 1);
                                   auto subscription = store.subscribe(record);

                                   then("each change has its number, and what changes nothing says when it last held", [&] {
                                       check(store.set("theme", "1").value() == 2);
                                       check(store.set("theme", "1").value() == 2);
                                       check(store.remove("absent").value() == 2);
                                       check(store.remove("theme").value() == 3);
                                       check(store.set("accent", "2").value() == 4);
                                       check(store.clear().value() == 6);
                                       check(store.clear().value() == 6);
                                       check(!store.set("", "1"));
                                       check(told == Lines{"2 theme=1", "3 theme=(removed)", "4 accent=2", "5 accent=(removed)", "6 before=(removed)"});
                                   });
                                   then("a handle that is dropped, or outlives the store, tells nothing", [&] {
                                       subscription.reset();
                                       check(store.set("theme", "1").has_value());
                                       check(told.empty());
                                       std::optional<PreferenceStore> brief(std::in_place, PreferenceStore::fileOf("brief", directory.path()));
                                       const auto                     longer = brief->subscribe(record);
                                       brief.reset();
                                   });
                                   then("a change that was not kept is not told, nor numbered", [&] {
                                       std::filesystem::create_directory(directory.path() / "blocked.preferences.json");
                                       PreferenceStore stuck(PreferenceStore::fileOf("blocked", directory.path()));
                                       const auto      watched = stuck.subscribe(record);
                                       check(stuck.set("theme", "1").error() == PreferenceFailure::failed);
                                       check(told.empty());
                                       std::filesystem::remove(directory.path() / "blocked.preferences.json");
                                       check(stuck.set("theme", "2").value() == 1);
                                       check(told == Lines{"1 theme=2"});
                                   });
                                   then("a handler reads and changes the preferences, and what it changes is told after", [&] {
                                       const auto answering = store.subscribe([&](const PreferenceChange& change) {
                                           if (change.key == "language")
                                               check(store.set("direction", "rtl").has_value());
                                       });
                                       const auto last      = store.subscribe([&](const PreferenceChange& change) {
                                           told.push_back(change.key + " seen, direction " + store.get("direction").value_or("none"));
                                       });
                                       check(store.set("language", "ar").has_value());
                                       check(told
                                             == Lines{"2 language=ar", "language seen, direction rtl", "3 direction=rtl", "direction seen, direction rtl"});
                                   });
                                   then("a handler that throws keeps neither the change nor the others from being told", [&] {
                                       const auto throwing = store.subscribe([](const PreferenceChange&) {
                                           throw std::runtime_error("handler");
                                       });
                                       const auto last     = store.subscribe(record);
                                       check(store.set("theme", "1").has_value());
                                       check(told == Lines{"2 theme=1", "2 theme=1"});
                                   });
                                   then("changes of several threads are told one at a time, in their order", [&] {
                                       std::vector<std::uint64_t> revisions;
                                       const auto                 watched = store.subscribe([&](const PreferenceChange& change) {
                                           revisions.push_back(change.revision);  // no lock: a race here is what a sanitizer would report
                                       });
                                       const auto                 change  = [&store](const std::string& key) {
                                           for (int round = 0; round < 50; ++round)
                                               static_cast<void>(store.set(key, std::to_string(round)));
                                       };
                                       {
                                           std::jthread one(change, "one"), two(change, "two");
                                           change("three");
                                       }
                                       requireEqual(revisions.size(), std::size_t{150});
                                       for (std::size_t at = 0; at < revisions.size(); ++at)
                                           requireEqual(revisions[at], std::uint64_t{at + 2});
                                   });
                               }};
