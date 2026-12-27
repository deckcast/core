// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/process.hpp>
#include <deckcast/base/text.hpp>

#include <gtest/gtest.h>

#include <string>

#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace dc {
namespace {

/// Gives the input to a program, and reads its output and its exit code.
TEST(Process, RunsAProgramWithInputAndOutput) {
#if defined(_WIN32)
    auto r = run_process({"cmd.exe", "/c", "findstr", "x"}, "a x line\r\nno\r\n");
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(r.value().exit_code, 0);
    EXPECT_NE(r.value().output.find("a x line"), std::string::npos);
    auto code = run_process({"cmd.exe", "/c", "exit 3"});
#else
    auto r = run_process({"sh", "-c", "grep x; echo done >&2"}, "a x line\nno\n");
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(r.value().exit_code, 0);
    EXPECT_EQ(r.value().output, "a x line\ndone\n");
    auto code = run_process({"sh", "-c", "exit 3"});
#endif
    ASSERT_TRUE(code.ok());
    EXPECT_EQ(code.value().exit_code, 3);
}

/// A program that is not there and an empty command fail.
TEST(Process, FailsForAMissingProgram) {
    auto missing = run_process({"deckcast-no-such-program-0123"});
    ASSERT_FALSE(missing.ok());
    EXPECT_EQ(missing.error().code, ErrorCode::io);
    EXPECT_EQ(run_process({}).error().code, ErrorCode::invalid_argument);
}

/// The elevation check gives an answer on each system, and the restart is unsupported outside Windows. The test
/// does not start the UAC prompt on Windows.
TEST(Process, TellsTheElevation) {
#if defined(_WIN32)
    (void)process_is_elevated();
#else
    EXPECT_EQ(process_is_elevated(), ::geteuid() == 0);
    EXPECT_EQ(restart_elevated({"--x"}).error().code, ErrorCode::unsupported);
#endif
}

/// Each computer has a name for people, without spaces at its ends.
TEST(Process, GivesTheNameOfTheComputer) {
    const std::string name = computer_name();
    EXPECT_FALSE(name.empty());
    EXPECT_EQ(name, text::trim(name));
}

}  // namespace
}  // namespace dc
