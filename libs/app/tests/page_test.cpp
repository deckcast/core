// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of the page base class and the job panel.

#include <deckcast/app/page.hpp>
#include <deckcast/base/background_worker.hpp>

#include <gtest/gtest.h>

#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

namespace dc::app {
namespace {

/// A page with a notice row, a bar and a worker thread.
class TestPage final : public Page, public BackgroundWorker {
public:
    /// Builds the page in a column.
    TestPage(ui::Root& root, ui::Stack& column, Post post, JobDisplay* jobs) : Page(root, std::move(post), jobs) {
        add_notices(column);
        bar = &column.emplace<ui::ProgressBar>(0.0F);
    }
    /// Stops the worker thread.
    ~TestPage() override { stop_worker(); }

    using BackgroundWorker::run_worker;
    using Page::clear_job;
    using Page::job_progress;
    using Page::show_notice;

    ui::ProgressBar* bar;
    int logged{0};

protected:
    /// Counts the notices.
    void notice_shown(ui::NoticeKind /*kind*/, const std::string& /*title*/, const std::string& /*detail*/) override {
        ++logged;
    }
};

/// A root with a job panel and a page.
struct Fixture {
    ui::Root root{ui::Theme::make(ui::Product::dub, ui::Mode::dark)};
    ui::Stack& column{root.set_content(std::make_unique<ui::Stack>(ui::Axis::vertical))};
    JobPanel& jobs{column.emplace<JobPanel>()};
    std::mutex mutex;
    std::deque<std::function<void()>> posted;
    TestPage page{root, column, [this](std::function<void()> task) { post(std::move(task)); }, &jobs};

    /// Keeps a function for run_posted. Any thread can call it.
    void post(std::function<void()> task) {
        const std::lock_guard lock(mutex);
        posted.push_back(std::move(task));
    }

    /// Runs the posted functions, as the event loop does.
    void run_posted() {
        const std::lock_guard lock(mutex);
        for (; !posted.empty(); posted.pop_front()) {
            posted.front()();
        }
    }
};

/// Checks that one notice shows at a time and that an empty title hides it.
TEST(Page, ShowsOneNotice) {
    Fixture f;
    EXPECT_EQ(f.page.notice_text(), "");
    f.page.show_notice(ui::NoticeKind::info, "Ready", "Put in a disc.");
    EXPECT_NE(f.page.notice_text().find("Put in a disc."), std::string::npos);
    f.page.show_notice(ui::NoticeKind::error, "Read error");
    EXPECT_NE(f.page.notice_text().find("Read error"), std::string::npos);
    EXPECT_EQ(f.page.notice_text().find("Ready"), std::string::npos);
    f.page.show_notice(ui::NoticeKind::error, "");
    EXPECT_EQ(f.page.notice_text(), "");
    EXPECT_EQ(f.page.logged, 3);
}

/// Checks that the progress of a worker thread comes to the bar and the panel on the UI thread, and stops when the job
/// is not active.
TEST(Page, ShowsTheProgressOfAJob) {
    Fixture f;
    bool active = true;
    f64 last = -1.0;
    const auto progress =
        f.page.job_progress(*f.page.bar, "Rip", "Track 1", [&] { return active; }, [&](f64 p) { last = p; });
    EXPECT_EQ(f.jobs.job_text(), "Rip");
    f.page.run_worker([&] { progress(0.5); });
    f.page.wait_for_worker();
    EXPECT_FLOAT_EQ(f.page.bar->progress(), 0.0F);
    f.run_posted();
    EXPECT_FLOAT_EQ(f.page.bar->progress(), 0.5F);
    EXPECT_DOUBLE_EQ(last, 0.5);
    active = false;
    progress(0.9);
    f.run_posted();
    EXPECT_FLOAT_EQ(f.page.bar->progress(), 0.5F);
    f.page.clear_job();
    EXPECT_EQ(f.jobs.job_text(), "No jobs");
}

}  // namespace
}  // namespace dc::app
