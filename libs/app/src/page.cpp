// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/app/page.hpp>

#include <algorithm>
#include <memory>
#include <utility>

namespace dc::app {

/// Asks the context of the root.
void relayout(ui::Root& root) {
    root.context().invalidate_layout();
    root.context().invalidate();
}

/// Makes the two texts and the bar.
JobPanel::JobPanel(std::string title) : ui::Panel(std::move(title)) {
    auto& column = set_body(std::make_unique<ui::Stack>(ui::Axis::vertical, 6.0F));
    column.set_padding(ui::Insets::all(8)).set_align(ui::Align::stretch);
    name_ = &column.emplace<ui::Label>("No jobs", ui::TextRole::caption);
    step_ = &column.emplace<ui::Label>("", ui::TextRole::small);
    bar_ = &column.emplace<ui::ProgressBar>(0.0F);
    step_->set_visible(false);
    bar_->set_visible(false);
}

/// Hides the step and the bar when no job runs. The caller asks for the layout.
void JobPanel::show_job(const std::string& name, const std::string& step, f32 progress) {
    const bool busy = !name.empty();
    name_->set_text(busy ? name : std::string("No jobs"));
    step_->set_text(step);
    step_->set_visible(busy && !step.empty());
    bar_->set_progress(std::clamp(progress, 0.0F, 1.0F));
    bar_->set_visible(busy);
}

/// Keeps the parts of the window that the page needs.
Page::Page(ui::Root& root, Post post, JobDisplay* jobs) : root_(root), post_(std::move(post)), jobs_(jobs) {}

/// Makes a hidden notice of each kind.
void Page::add_notices(ui::Stack& column) {
    for (const auto kind :
         {ui::NoticeKind::info, ui::NoticeKind::success, ui::NoticeKind::warning, ui::NoticeKind::error}) {
        auto& notice = column.emplace<ui::Notice>(kind, "");
        notice.set_visible(false);
        notices_.push_back(&notice);
    }
}

/// The root owns the dialog.
void Page::open_dialog(std::unique_ptr<ui::Dialog> dialog) {
    ui::Dialog::show(root_.context(), std::move(dialog));
    relayout();
}

/// Shows one notice and hides the others.
void Page::show_notice(ui::NoticeKind kind, const std::string& title, const std::string& detail) {
    notice_shown(kind, title, detail);
    for (ui::Notice* n : notices_) {
        const bool show = !title.empty() && n->kind() == kind;
        n->set_visible(show);
        if (show) {
            n->set_text(title, detail);
        }
    }
    relayout();
}

/// Does nothing.
void Page::notice_shown(ui::NoticeKind /*kind*/, const std::string& /*title*/, const std::string& /*detail*/) {}

/// Gives the accessible name of the visible notice.
std::string Page::notice_text() const {
    const auto shown = std::ranges::find_if(notices_, [](const ui::Notice* n) { return n->visible(); });
    return shown == notices_.end() ? std::string() : (*shown)->accessible_name();
}

/// The parts of a job on the screen. All posts share one copy, so that a post is cheap.
struct Page::ShownJob {
    ui::ProgressBar& bar;
    std::string job;
    std::string step;
    std::function<bool()> active;
    Progress also;
};

/// Changes the bar of the page and the job display.
void Page::show_progress(const ShownJob& job, f64 progress) {
    job.bar.set_progress(static_cast<f32>(progress));
    if (jobs_ != nullptr) {
        jobs_->show_job(job.job, job.step, static_cast<f32>(progress));
    }
}

/// Shows no progress yet, and gives a function that posts each value to the UI thread.
Page::Progress Page::job_progress(ui::ProgressBar& bar, std::string job, std::string step, std::function<bool()> active,
                                  Progress also) {
    const auto shown = std::make_shared<const ShownJob>(
        ShownJob{bar, std::move(job), std::move(step), std::move(active), std::move(also)});
    show_progress(*shown, 0.0);
    relayout();
    return [this, shown](f64 progress) {
        post_([this, shown, progress] {
            if (!shown->active()) {
                return;
            }
            show_progress(*shown, progress);
            if (shown->also) {
                shown->also(progress);
            }
            root_.context().invalidate();
        });
    };
}

/// Shows an empty job.
void Page::clear_job() {
    if (jobs_ != nullptr) {
        jobs_->show_job({}, {}, 0.0F);
        relayout();
    }
}

/// Adds the three texts and the empty space below them.
void fill_plan_page(ui::Stack& page, std::string title, std::string plan, std::string note) {
    page.emplace<ui::Label>(std::move(title), ui::TextRole::heading);
    page.emplace<ui::Label>(std::move(plan), ui::TextRole::body).set_wrap(true);
    page.emplace<ui::Label>(std::move(note), ui::TextRole::caption);
    page.emplace<ui::Spacer>();
}

}  // namespace dc::app
