// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-05
//
// WebFront — tests/unit
// Role: The verified updater: signatures, refused candidates, interrupted swaps and rollback.
// Thread: worker-safe | Alloc: heap-init
// LLM: the signatures were produced by `openssl dgst -sha256 -sign`; the private keys were discarded, so changing a signed content needs a new key

#include "TemporaryDirectory.hpp"
#include <webfront/components/update/Updater.hpp>
#include <webfront/testing/Bdd.hpp>

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <thread>

using namespace webfront::bdd;
using namespace webfront::update;

namespace {

constexpr std::string_view              publicKey  = R"(-----BEGIN PUBLIC KEY-----
MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAE3Q9+chWM/vkKQeQYy811WJMEENjv
U/zR6e3wCr0XVOT+J/DzddTDnrzNeP7eV/fDClc61258PfU0HZ11MtJBqA==
-----END PUBLIC KEY-----
)";
constexpr std::string_view              otherKey   = R"(-----BEGIN PUBLIC KEY-----
MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAEs/3j32NC6Td9+Z9GdLMh9j4AwjCX
sDEp8LgSKg5v4a57yHSrfYlJG3fFuwhCRknlBiehrHGNXmbQRJpB7CrAZg==
-----END PUBLIC KEY-----
)";
constexpr std::string_view              rsaKey     = R"(-----BEGIN PUBLIC KEY-----
MIIBIjANBgkqhkiG9w0BAQEFAAOCAQ8AMIIBCgKCAQEA
-----END PUBLIC KEY-----
)";
constexpr std::string_view              oldContent = "old version 1\n";
constexpr std::string_view              newContent = "new version 2\n";
constexpr std::array<unsigned char, 71> newSignature{0x30, 0x45, 0x02, 0x20, 0x63, 0x1d, 0xf3, 0xc8, 0xf0, 0x42, 0xc1, 0x7d, 0x37, 0x4e, 0x38, 0x84, 0xc0, 0xfb,
                                                     0x19, 0x26, 0x87, 0x9a, 0xc3, 0xed, 0x35, 0x03, 0x9c, 0x9a, 0xd2, 0xc9, 0xc8, 0xf5, 0xab, 0xb4, 0x3b, 0xed,
                                                     0x02, 0x21, 0x00, 0x96, 0x8e, 0x88, 0x4a, 0xad, 0xaf, 0xfe, 0xf8, 0x47, 0x0d, 0x1e, 0x88, 0x55, 0xd7, 0xbf,
                                                     0xc5, 0xea, 0x87, 0x97, 0x9f, 0x6d, 0x6b, 0x07, 0xf5, 0x0d, 0x1d, 0xb9, 0x5e, 0x24, 0x0a, 0xdd, 0x38};
constexpr std::array<unsigned char, 71> patternSignature{
    0x30, 0x45, 0x02, 0x20, 0x72, 0xc9, 0x3c, 0x59, 0x85, 0x6d, 0xb1, 0x3d, 0x0e, 0x28, 0xb5, 0x3b, 0xe6, 0xfe, 0xce, 0x6e, 0xbf, 0x40, 0x39, 0xe2,
    0xf8, 0x89, 0x44, 0x26, 0x3a, 0x98, 0x47, 0x8d, 0xad, 0x27, 0xc2, 0x5a, 0x02, 0x21, 0x00, 0xf3, 0x9b, 0x2e, 0xb3, 0xa5, 0xd5, 0x17, 0x1f, 0xc1,
    0x26, 0x87, 0x67, 0xbd, 0x72, 0xbe, 0x66, 0x59, 0x9b, 0x70, 0x08, 0xda, 0x45, 0xed, 0xfe, 0xac, 0xba, 0x0b, 0x59, 0xb6, 0x9e, 0x2f, 0x17};

template <std::size_t N>
std::vector<std::byte> bytes(const std::array<unsigned char, N>& values) {
    std::vector<std::byte> result;
    for (const auto value : values)
        result.push_back(static_cast<std::byte>(value));
    return result;
}

void write(const std::filesystem::path& file, std::string_view content) {
    std::ofstream stream(file, std::ios::binary | std::ios::trunc);
    stream << content;
}

std::string read(const std::filesystem::path& file) {
    std::ifstream stream(file, std::ios::binary);
    return {std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{}};
}

/// An installed "application" of version 1 and a downloaded candidate of version 2.
struct Installation {
    webfront::test::TemporaryDirectory directory;
    std::filesystem::path              app{directory.path() / "app.exe"};
    std::filesystem::path              download{directory.path() / "download.bin"};
    PublicKey                          key{PublicKey::fromPem(publicKey)};
    std::vector<std::byte>             signature{bytes(newSignature)};
    Installation() {
        write(app, oldContent);
        write(download, newContent);
    }
    void apply(Updater::Checkpoint checkpoint = {}) {
        Updater{app, std::move(checkpoint)}.apply(download, signature, key);
    }
    [[nodiscard]] std::size_t files() const {
        return static_cast<std::size_t>(std::distance(std::filesystem::directory_iterator{directory.path()}, std::filesystem::directory_iterator{}));
    }
};

template <typename F>
std::optional<Errc> errorOf(F&& function) {
    try {
        function();
    } catch (const UpdateError& error) {
        return error.code();
    }
    return std::nullopt;
}

struct PowerCut { };

const Scenario signatures{"The updater accepts only the signature of the file by the application's key", [] {
                              Installation installation;
                              given("a file signed with openssl", [&] {
                                  require(verifySignature(installation.download, installation.signature, installation.key));
                              });
                              given("a signature of a file read in several blocks", [&] {
                                  std::string pattern;
                                  for (int i = 0; i < 1000; ++i)
                                      for (int byte = 0; byte < 256; ++byte)
                                          pattern.push_back(static_cast<char>(byte));
                                  write(installation.download, pattern);
                                  require(verifySignature(installation.download, bytes(patternSignature), installation.key));
                              });
                              given("another content, another key, a changed or truncated signature", [&] {
                                  require(!verifySignature(installation.download, installation.signature, PublicKey::fromPem(otherKey)));
                                  auto changed    = installation.signature;
                                  changed.back() ^= std::byte{1};
                                  require(!verifySignature(installation.download, changed, installation.key));
                                  changed = installation.signature;
                                  changed.pop_back();
                                  require(!verifySignature(installation.download, changed, installation.key));
                                  changed = installation.signature;
                                  changed.push_back(std::byte{0});
                                  require(!verifySignature(installation.download, changed, installation.key));
                                  require(!verifySignature(installation.download, {}, installation.key));
                                  write(installation.download, "new version 3\n");
                                  require(!verifySignature(installation.download, installation.signature, installation.key));
                              });
                              given("keys that are not ECDSA P-256 public keys", [&] {
                                  require(errorOf([] {
                                              (void)PublicKey::fromPem(rsaKey);
                                          })
                                          == Errc::invalidKey);
                                  require(errorOf([] {
                                              (void)PublicKey::fromPem("not a key");
                                          })
                                          == Errc::invalidKey);
                                  require(errorOf([] {
                                              (void)PublicKey::fromPem("-----END PUBLIC KEY----- -----BEGIN PUBLIC KEY-----");
                                          })
                                          == Errc::invalidKey);
                              });
                          }};

const Scenario refused{"A candidate with a wrong signature leaves the installation untouched", [] {
                           Installation installation;
                           write(installation.download, "tampered");
                           require(errorOf([&] {
                                       installation.apply();
                                   })
                                   == Errc::invalidSignature);
                           checkEqual(read(installation.app), std::string{oldContent});
                           checkEqual(installation.files(), std::size_t{2});
                           require(!Updater{installation.app}.rollback());
                       }};

const Scenario replaced{"An update keeps the former executable until it is confirmed", [] {
                            Installation installation;
                            installation.apply();
                            Updater updater{installation.app};
                            checkEqual(read(installation.app), std::string{newContent});
                            checkEqual(read(updater.backupPath()), std::string{oldContent});
                            require(errorOf([&] {
                                        installation.apply();
                                    })
                                    == Errc::pending);
                            when("the new version confirms", [&] {
                                updater.confirm();
                                require(!std::filesystem::exists(updater.backupPath()));
                                require(updater.recover() == Recovery::none);
                                checkEqual(read(installation.app), std::string{newContent});
                                checkEqual(installation.files(), std::size_t{2});
                            });
                        }};

const Scenario rolledBack{"A rollback puts the former executable back", [] {
                              Installation installation;
                              installation.apply();
                              Updater updater{installation.app};
                              require(updater.rollback());
                              checkEqual(read(installation.app), std::string{oldContent});
                              checkEqual(installation.files(), std::size_t{2});
                          }};

const Scenario unconfirmed{"A new version that is never confirmed is rolled back after the allowed starts", [] {
                               Installation installation;
                               installation.apply();
                               Updater updater{installation.app};
                               require(updater.recover(2) == Recovery::pending);
                               require(updater.recover(2) == Recovery::pending);
                               checkEqual(read(installation.app), std::string{newContent});
                               require(updater.recover(2) == Recovery::rolledBack);
                               checkEqual(read(installation.app), std::string{oldContent});
                               checkEqual(installation.files(), std::size_t{2});
                           }};

const Scenario interrupted{"An update interrupted at any step is repaired by recover()", [] {
                               for (const auto step : {Step::staged, Step::verified, Step::prepared, Step::movedAside, Step::swapped}) {
                                   Installation installation;
                                   bool         cut = false;
                                   try {
                                       installation.apply([&](Step reached) {
                                           if (reached == step)
                                               throw PowerCut{};
                                       });
                                   } catch (const PowerCut&) {
                                       cut = true;
                                   }
#if defined(_WIN32)
                                   require(cut);
#else
        if (step == Step::movedAside) continue;  // the swap is a single rename
        require(cut);
#endif
                                   Updater    updater{installation.app};
                                   const auto recovery = updater.recover();
                                   if (step == Step::swapped) {
                                       require(recovery == Recovery::pending);
                                       checkEqual(read(installation.app), std::string{newContent});
                                       require(updater.rollback());
                                   } else if (step == Step::movedAside) {
                                       require(recovery == Recovery::restored);
                                   } else if (step == Step::prepared) {
                                       require(recovery == Recovery::abandoned);
                                   } else {
                                       require(recovery == Recovery::none);
                                   }
                                   checkEqual(read(installation.app), std::string{oldContent});
                                   checkEqual(installation.files(), std::size_t{2});
                                   // The installation updates normally afterwards.
                                   installation.apply();
                                   checkEqual(read(installation.app), std::string{newContent});
                               }
                           }};

const Scenario missing{"recover() restores an executable lost between two renames", [] {
                           Installation installation;
                           Updater      updater{installation.app};
                           std::filesystem::rename(installation.app, updater.backupPath());
                           write(updater.stagedPath(), newContent);
                           write(updater.statePath(), "swapping");
                           require(updater.recover() == Recovery::restored);
                           checkEqual(read(installation.app), std::string{oldContent});
                           checkEqual(installation.files(), std::size_t{2});
                       }};

// The former executable is back (the rename of rollback() was done) but the state file survived the interruption.
const Scenario interruptedRollback{"recover() ends a rollback interrupted after the former executable is back", [] {
                                       for (const std::string_view state : {"pending 0", "pending 3", "swapping"}) {
                                           Installation installation;
                                           installation.apply();
                                           Updater updater{installation.app};
                                           std::filesystem::rename(updater.backupPath(), installation.app);
                                           write(updater.statePath(), state);
                                           require(updater.recover() == Recovery::rolledBack);
                                           require(updater.recover() == Recovery::none);
                                           checkEqual(read(installation.app), std::string{oldContent});
                                           checkEqual(installation.files(), std::size_t{2});
                                           installation.apply();
                                           checkEqual(read(installation.app), std::string{newContent});
                                       }
                                   }};

#if !defined(_WIN32)
// A link to itself exists and cannot be opened, whatever the user's rights.
const Scenario unreadableState{"An unreadable state file keeps the former executable", [] {
                                   Installation installation;
                                   installation.apply();
                                   Updater updater{installation.app};
                                   std::filesystem::remove(updater.statePath());
                                   std::filesystem::create_symlink(updater.statePath().filename(), updater.statePath());
                                   require(errorOf([&] {
                                               static_cast<void>(updater.recover());
                                           })
                                           == Errc::io);
                                   require(errorOf([&] {
                                               installation.apply();
                                           })
                                           == Errc::io);
                                   checkEqual(read(updater.backupPath()), std::string{oldContent});
                               }};
#endif

const Scenario unwritable{"An update that cannot start reports an error and changes nothing", [] {
                              Installation installation;
                              require(
                                  errorOf([&] {
                                      Updater{installation.directory.path() / "absent"}.apply(installation.download, installation.signature, installation.key);
                                  })
                                  == Errc::io);
                              require(errorOf([&] {
                                          Updater{installation.app}.apply(installation.directory.path() / "absent", installation.signature, installation.key);
                                      })
                                      == Errc::io);
                              checkEqual(read(installation.app), std::string{oldContent});
                              checkEqual(installation.files(), std::size_t{2});
                          }};

#if !defined(_WIN32)
const Scenario permissions{"The new executable keeps the permissions of the former one", [] {
                               Installation installation;
                               using enum std::filesystem::perms;
                               const auto mode = owner_all | group_read | group_exec;
                               std::filesystem::permissions(installation.app, mode);
                               installation.apply();
                               require(std::filesystem::status(installation.app).permissions() == mode);
                               require(Updater{installation.app}.rollback());
                               require(std::filesystem::status(installation.app).permissions() == mode);
                           }};
#endif

// The probe is a real program that runs until a file beside it appears: Windows forbids replacing a running image.
const Scenario running{"A running executable is replaced and rolled back", [] {
                           Installation installation;
                           const auto   program = installation.directory.path() / std::filesystem::path{UPDATER_PROBE}.filename();
                           std::filesystem::copy_file(UPDATER_PROBE, program);
                           const auto   started = installation.directory.path() / "started";
                           const auto   stop    = installation.directory.path() / "stop";
                           std::jthread process{[&] {
                               auto command = "\"" + program.string() + "\" \"" + started.string() + "\" \"" + stop.string() + "\"";
#if defined(_WIN32)
                               command = "\"" + command + "\"";  // cmd /c removes the outer pair
#endif
                               (void)std::system(command.c_str());
                           }};
                           struct Stop {
                               std::filesystem::path file;
                               ~Stop() {
                                   write(file, "");
                               }
                           } stopAtExit{stop};
                           requireEventually(
                               [&] {
                                   return std::filesystem::exists(started);
                               },
                               std::chrono::seconds{30});

                           Updater updater{program};
                           updater.apply(installation.download, installation.signature, installation.key);
                           checkEqual(read(program), std::string{newContent});
                           require(updater.rollback());
                           require(std::filesystem::file_size(program) == std::filesystem::file_size(UPDATER_PROBE));
                       }};

}  // namespace
