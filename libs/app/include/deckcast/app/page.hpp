// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The parts that the pages of a window share: the notices and the progress of a job. A page that works in the
/// background also derives from dc::BackgroundWorker.

#include <functional>
#include <string>
#include <vector>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/ui.hpp>

namespace dc::app {

/// Runs a function on the UI thread later. A worker thread sends its results back with it. Application::post is one.
using Post = std::function<void(std::function<void()>)>;

/// Asks for a new layout and a repaint of a root.
void relayout(ui::Root& root);

/// Holds the pages of a window. PageStack has one column of widgets for each page. PanelView has movable panels.
class PageHost {
public:
    /// Frees the host.
    virtual ~PageHost() = default;
    /// Shows a page. Gives false when there is no such page.
    virtual bool show(usize index) = 0;
    /// Gives the page on the screen.
    [[nodiscard]] virtual usize current() const noexcept = 0;
    /// Gives the number of pages.
    [[nodiscard]] virtual usize count() const noexcept = 0;

protected:
    /// Makes the base part.
    PageHost() = default;
    /// Copies the base part.
    PageHost(const PageHost&) = default;
    PageHost& operator=(const PageHost&) = default;
};

/// Shows the job that runs. A window implements it for its pages, for example with a JobPanel.
class JobDisplay {
public:
    /// Frees the display.
    virtual ~JobDisplay() = default;
    /// Shows a job with its name, its step and its progress from 0 to 1. An empty name shows that no job runs.
    virtual void show_job(const std::string& name, const std::string& step, f32 progress) = 0;

protected:
    /// Makes the base part.
    JobDisplay() = default;
    /// Copies the base part.
    JobDisplay(const JobDisplay&) = default;
    JobDisplay& operator=(const JobDisplay&) = default;
};

/// A panel that shows one job: the name, the step and a progress bar. With no job, it shows "No jobs".
class JobPanel final : public ui::Panel, public JobDisplay {
public:
    /// Makes the panel with a title.
    explicit JobPanel(std::string title = "Jobs");

    /// Shows a job.
    void show_job(const std::string& name, const std::string& step, f32 progress) override;

    /// Gives the name on the screen, for the tests.
    [[nodiscard]] const std::string& job_text() const noexcept { return name_->text(); }

private:
    ui::Label* name_;
    ui::Label* step_;
    ui::ProgressBar* bar_;
};

/// The base class of one page of a window. It shows one notice at a time and the progress of a job. The root and the
/// job display must live longer than the page. The widgets belong to the root.
class Page {
public:
    Page(const Page&) = delete;
    Page& operator=(const Page&) = delete;
    Page(Page&&) = delete;
    Page& operator=(Page&&) = delete;
    /// Destroys the page.
    virtual ~Page() = default;

    /// Gives the title and the detail of the notice on the screen, or an empty text.
    [[nodiscard]] std::string notice_text() const;

protected:
    /// Gets the progress of a job, from 0 to 1.
    using Progress = std::function<void(f64)>;

    /// Keeps the root, the post function and the job display. jobs can be nullptr when the window shows no jobs.
    Page(ui::Root& root, Post post, JobDisplay* jobs = nullptr);

    /// Adds the notices, one for each kind, to a column. They are hidden until show_notice.
    void add_notices(ui::Stack& column);
    /// Shows the notice of a kind, and hides the others. An empty title hides all notices.
    void show_notice(ui::NoticeKind kind, const std::string& title, const std::string& detail = {});
    /// Runs in show_notice before the change, for example to write the notice to a log. The default does nothing.
    virtual void notice_shown(ui::NoticeKind kind, const std::string& title, const std::string& detail);
    /// Shows a dialog above the window.
    void open_dialog(std::unique_ptr<ui::Dialog> dialog);
    /// Asks for a new layout and a repaint.
    void relayout() { app::relayout(root_); }

    /// Starts to show the progress of a job in a bar and in the job display. Gives the function that the worker thread
    /// calls with the progress from 0 to 1. The function posts to the UI thread. There, while active() gives true, the
    /// page shows the progress and calls also(), when there is one.
    [[nodiscard]] Progress job_progress(ui::ProgressBar& bar, std::string job, std::string step,
                                        std::function<bool()> active, Progress also = {});
    /// Shows that no job runs.
    void clear_job();

    ui::Root& root_;    ///< The root of the window.
    Post post_;         ///< Runs a function on the UI thread.
    JobDisplay* jobs_;  ///< Shows the job, or nullptr.

private:
    struct ShownJob;

    /// Shows the progress of a job in its bar and in the job display.
    void show_progress(const ShownJob& job, f64 progress);

    std::vector<ui::Notice*> notices_;
};

/// Fills a page that a later version adds: its title, what it will do, and a note.
void fill_plan_page(ui::Stack& page, std::string title, std::string plan, std::string note);

}  // namespace dc::app
