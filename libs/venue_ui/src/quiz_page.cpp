// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/quiz_page.hpp>

#include "id_table.hpp"
#include "setting_fields.hpp"

#include <deckcast/app/form.hpp>

#include <algorithm>
#include <utility>

namespace dc::venue_ui {

namespace {

using venue::QuizKind;
using venue::QuizPhase;
using venue::QuizQuestion;
using venue::QuizRound;
using venue::QuizState;
using venue::QuizStore;

/// The time that one click adds.
constexpr s64 more_ms = 5000;
/// The number of questions that one click makes from songs.
constexpr usize music_questions = 10;
/// The longest question and the longest answer that a person can type. A longer text is too small on a screen.
constexpr usize longest_question = 200;
constexpr usize longest_answer = 80;

/// The times to answer.
constexpr std::array<s64, 5> answer_times{10'000, 15'000, 20'000, 30'000, 60'000};

/// The texts of the kinds of questions from songs, in the order of QuizKind.
constexpr std::array kind_names{"Name the song", "Who sings it", "The year", "Finish the lyric", "The film"};

/// Gives a time in seconds, for example "15 s".
std::string seconds_text(s64 ms) {
    return std::to_string((ms + 500) / 1000) + " s";
}

/// Gives a place in a song, for example "0:58".
std::string song_time(s64 ms) {
    return ui::format_time(static_cast<f64>(ms) / 1000.0);
}

/// Gives the song of a question with its part, or an empty text.
std::string clip_text(const venue::QuizClip& clip) {
    if (clip.track == 0) {
        return "";
    }
    return clip.title + " · " + song_time(clip.from_ms) + " – " + song_time(clip.to_ms);
}

/// Gives the change of a place, for example "+2".
std::string moved_text(s64 moved) {
    return moved == 0 ? "" : (moved > 0 ? "+" : "") + std::to_string(moved);
}

/// Adds the list of the times to answer to a form.
ui::Dropdown& add_time_field(app::Form& form, s64 present) {
    std::vector<std::string> texts;
    usize selected = 1;
    for (usize i = 0; i < answer_times.size(); ++i) {
        texts.push_back(std::to_string(answer_times[i] / 1000) + " seconds");
        selected = answer_times[i] == present ? i : selected;
    }
    return form.add_choice("Time to answer", std::move(texts), selected);
}

/// The dialog of one question that the host writes.
class QuestionForm {
public:
    /// Adds the fields. The right answer has its own field, so that the host cannot forget to mark it.
    QuestionForm(app::Form& form, const QuizQuestion& question)
        : text_(form.add_text("Question", question.text, "Which band has two guitar players?")) {
        std::vector<std::string> choices = question.choices;
        if (static_cast<usize>(question.right) < choices.size()) {
            const auto right = choices.begin() + static_cast<ssize>(question.right);
            std::rotate(choices.begin(), right, right + 1);
        }
        choices.resize(venue::max_choices);
        for (usize i = 0; i < venue::max_choices; ++i) {
            choices_[i] = &form.add_text(i == 0 ? "Right answer" : "Wrong answer " + std::to_string(i), choices[i],
                                         i < 2 ? "" : "Not necessary");
        }
        time_ = &add_time_field(form, question.answer_ms);
        form.add_note("The guests see the answers in a mixed order.");
    }

    /// Writes the fields to a question, with the answers in a random order. Gives a text for the host when the input
    /// has a problem.
    [[nodiscard]] std::string read(QuizQuestion& question, std::mt19937& random) const {
        question.text = text_.text();
        question.choices.clear();
        for (const ui::TextField* field : choices_) {
            if (!field->text().empty()) {
                question.choices.push_back(field->text());
            }
        }
        if (question.text.empty() || choices_[0]->text().empty() || question.choices.size() < 2) {
            return "Type the question, the right answer and one wrong answer or more.";
        }
        if (question.text.size() > longest_question ||
            std::ranges::any_of(question.choices, [](const std::string& c) { return c.size() > longest_answer; })) {
            return "The text is too long for the screens.";
        }
        const std::string right = question.choices.front();
        std::ranges::shuffle(question.choices, random);
        question.right = std::ranges::find(question.choices, right) - question.choices.begin();
        std::vector<std::string> sorted = question.choices;
        std::ranges::sort(sorted);
        if (std::ranges::adjacent_find(sorted) != sorted.end()) {
            return "Two answers are the same.";
        }
        question.answer_ms = answer_times[time_->selected()];
        return {};
    }

private:
    ui::TextField& text_;
    std::array<ui::TextField*, venue::max_choices> choices_{};
    ui::Dropdown* time_{nullptr};
};

}  // namespace

/// Uses the time, because a question that is asked is not always open.
const char* quiz_state_text(const QuizQuestion& question, s64 now_ms) noexcept {
    switch (question.state) {
        case QuizState::ready: return "Ready";
        case QuizState::asked: break;
        case QuizState::shown: return "Done";
        case QuizState::skipped: return "Skipped";
    }
    switch (question.phase(now_ms)) {
        case QuizPhase::open: return "On the screens";
        case QuizPhase::time_up: return "Time is up";
        default: return "Starts soon";
    }
}

/// Builds the panels in two columns. The link calls the page on the UI thread only.
QuizPage::QuizPage(ui::Root& root, ui::Stack& column, app::Post post, std::unique_ptr<QuizStore> store, Options options)
    : Page(root, post),
      options_(std::move(options)),
      link_(std::move(store), options_.player, std::move(post), options_.now, options_.times) {
    column.set_gap(12);
    add_notices(column);
    auto& row = column.emplace<ui::Stack>(ui::Axis::horizontal, 12.0F);
    row.set_flex(1);
    auto& left = row.emplace<ui::Stack>(ui::Axis::vertical, 12.0F);
    left.set_flex(3);
    build_round(left);
    if (options_.songs) {
        build_music(left);
    }
    auto& right = row.emplace<ui::Stack>(ui::Axis::vertical, 12.0F);
    right.set_flex(2);
    build_now(right);
    build_players(right);
    show_view({});

    link_.on_view([this](const QuizView& view) { show_view(view); });
    link_.on_error(
        [this](const Error& error) { show_notice(ui::NoticeKind::warning, "The quiz did not change", error.message); });
    link_.on_connection([this](const std::string& problem) {
        show_notice(ui::NoticeKind::warning, problem.empty() ? "" : "No connection to the database", problem);
    });
}

/// The buttons for one question are below the table.
void QuizPage::build_round(ui::Stack& column) {
    auto body = std::make_unique<ui::Stack>(ui::Axis::vertical, 10.0F);
    auto& top = body->emplace<ui::Stack>(ui::Axis::horizontal, 8.0F);
    rounds_ = &top.emplace<ui::Dropdown>(std::vector<std::string>{});
    rounds_->set_accessible_name("Round");
    rounds_->set_flex(1);
    rounds_->on_change([this](usize index) {
        round_ = index < view_.plan.rounds.size() ? view_.plan.rounds[index].id : 0;
        show_questions();
        show_now();
    });
    change_round_ = &top.emplace<ui::Button>("Change the round");
    change_round_->on_click([this] {
        if (const QuizRound* present = round()) {
            edit_round(*present);
        }
    });
    new_round_ = &top.emplace<ui::Button>("New round");
    new_round_->on_click([this] {
        QuizRound next;
        next.title = "Round " + std::to_string(view_.plan.rounds.size() + 1);
        edit_round(next);
    });

    // The order of the rows is the order of the questions, so the columns do not sort.
    questions_ = &body->emplace<detail::IdTable>(
        std::vector<ui::Column>{{"#", 36, 0, ui::TextAlign::right, true, false},
                                {"Question", 160, 3, ui::TextAlign::left, false, false},
                                {"Right answer", 110, 2, ui::TextAlign::left, false, false},
                                {"Time", 60, 0, ui::TextAlign::right, true, false},
                                {"State", 124, 0, ui::TextAlign::left, false, false}});
    questions_->set_accessible_name("Questions of the round");
    questions_->set_flex(1);
    questions_->on_selection_change([this] { question_selected(); });
    questions_->on_activate([this](usize) {
        if (const QuizQuestion* question = selected(); question != nullptr && question->state == QuizState::ready) {
            edit_question(*question);
        }
    });

    auto& buttons = body->emplace<ui::Stack>(ui::Axis::horizontal, 8.0F);
    add_ = &buttons.emplace<ui::Button>("Add a question");
    add_->on_click([this] {
        QuizQuestion question;
        question.round = round_;
        edit_question(question);
    });
    change_ = &buttons.emplace<ui::Button>("Change");
    change_->on_click([this] {
        if (const QuizQuestion* question = selected()) {
            edit_question(*question);
        }
    });
    remove_ = &buttons.emplace<ui::Button>("Remove");
    remove_->on_click([this] { ask_remove_question(); });
    ask_ = &buttons.emplace<ui::Button>("Ask it now");
    ask_->on_click([this] {
        const QuizQuestion* question = selected();
        if (question == nullptr) {
            return;
        }
        if (question->state == QuizState::ready) {
            link_.ask(question->id);
        } else {
            link_.edit([night = question->night, id = question->id](QuizStage& stage, venue::NightId&) {
                return stage.store->ask_again(night, id);
            });
        }
    });
    buttons.emplace<ui::Spacer>();
    length_ = &buttons.emplace<ui::Label>("", ui::TextRole::caption);
    auto& panel = column.emplace<ui::Panel>("Rounds and questions");
    panel.set_body(std::move(body));
    panel.set_flex(1);
}

/// The settings are only for the next click, so the page does not save them.
void QuizPage::build_music(ui::Stack& column) {
    auto form = std::make_unique<app::Form>();
    detail::SettingFields fields(*form, [] {});
    for (usize i = 0; i < kinds_.size(); ++i) {
        fields.check(kind_names[i], kinds_[i]);
    }
    add_time_field(*form, music_answer_ms_).on_change([this](usize index) { music_answer_ms_ = answer_times[index]; });
    music_ = &form->emplace<ui::Stack>(ui::Axis::horizontal, 8.0F)
                  .emplace<ui::Button>("Make " + std::to_string(music_questions) + " questions");
    music_->on_click([this] { add_from_music(); });
    form->add_note("The wrong answers come from songs of the same style and years.").set_wrap(true);
    column.emplace<ui::Panel>("Questions from your music").set_body(std::move(form));
}

/// The picture is the same as on the screens.
void QuizPage::build_now(ui::Stack& column) {
    auto body = std::make_unique<ui::Stack>(ui::Axis::vertical, 10.0F);
    screen_ = &body->emplace<ui::QuestionView>();
    answered_ = &body->emplace<ui::Label>("");
    answers_ =
        &body->emplace<detail::IdTable>(std::vector<ui::Column>{{"Answer", 120, 1, ui::TextAlign::left, false, false},
                                                                {"", 56, 0, ui::TextAlign::left, false, false},
                                                                {"Guests", 64, 0, ui::TextAlign::right, true, false}});
    answers_->set_accessible_name("Answers of the guests");
    answers_->set_fixed_size({0, 148});
    auto& first = body->emplace<ui::Stack>(ui::Axis::horizontal, 8.0F);
    main_ = &first.emplace<ui::Button>("Start the round", ui::ButtonKind::primary);
    main_->on_click([this] { main_action(); });
    more_time_ = &first.emplace<ui::Button>("Add " + seconds_text(more_ms));
    more_time_->on_click([this] { link_.add_time(more_ms); });
    skip_ = &first.emplace<ui::Button>("Skip");
    skip_->on_click([this] { link_.skip(); });
    auto& second = body->emplace<ui::Stack>(ui::Axis::horizontal, 8.0F);
    pause_ = &second.emplace<ui::Button>("Pause the quiz");
    pause_->on_click([this] { link_.set_paused(!view_.paused); });
    end_ = &second.emplace<ui::Button>("End the quiz");
    end_->on_click([this] { link_.stop(); });
    phones_ = &body->emplace<ui::Label>("The quiz is off on the phones. Turn on “Play the quiz” on the page Guests.");
    phones_->set_wrap(true);
    column.emplace<ui::Panel>("On the screens now").set_body(std::move(body));
}

/// The table has the best player first.
void QuizPage::build_players(ui::Stack& column) {
    auto body = std::make_unique<ui::Stack>(ui::Axis::vertical, 10.0F);
    players_ =
        &body->emplace<detail::IdTable>(std::vector<ui::Column>{{"Place", 54, 0, ui::TextAlign::right, true, false},
                                                                {"Name", 90, 1, ui::TextAlign::left, false, false},
                                                                {"Right", 72, 0, ui::TextAlign::right, true, false},
                                                                {"Points", 72, 0, ui::TextAlign::right, true, false},
                                                                {"Moved", 62, 0, ui::TextAlign::right, true, false}});
    players_->set_accessible_name("Players");
    players_->set_flex(1);
    players_->on_selection_change([this] { block_->set_enabled(options_.block && players_->selected_id()); });
    auto& buttons = body->emplace<ui::Stack>(ui::Axis::horizontal, 8.0F);
    block_ = &buttons.emplace<ui::Button>("Remove the player");
    block_->on_click([this] { ask_block(); });
    block_->set_visible(static_cast<bool>(options_.block));
    auto& panel = column.emplace<ui::Panel>("Players");
    panel.set_body(std::move(body));
    panel.set_flex(1);
}

/// Shows a second only when it changed. The states of the table change with the time too.
void QuizPage::tick() {
    link_.tick();
    show_now();
}

/// Keeps the copy for the ticks.
void QuizPage::show_view(const QuizView& view) {
    view_ = view;
    show_rounds();
    show_questions();
    show_players();
    show_now();
    relayout();
}

/// The list gets new texts only when they are different, because this closes the open list.
void QuizPage::show_rounds() {
    const auto& rounds = view_.plan.rounds;
    if (rounds_before_ && rounds.size() > *rounds_before_) {
        round_ = rounds.back().id;
        rounds_before_.reset();
    }
    if (round() == nullptr) {
        // The first round with a question that nobody saw, or else the last round.
        const auto open =
            std::ranges::find_if(rounds, [this](const QuizRound& r) { return view_.plan.next_in(r.id) != nullptr; });
        round_ = rounds.empty() ? 0 : open != rounds.end() ? open->id : rounds.back().id;
    }
    std::vector<std::string> titles;
    for (const QuizRound& r : rounds) {
        const usize count = view_.plan.questions_of(r.id).size();
        titles.push_back(r.title + " · " + std::to_string(count) + (count == 1 ? " question" : " questions"));
    }
    if (titles.empty()) {
        titles.emplace_back(view_.night == 0 ? "There is no night now" : "No round");
    }
    if (titles != titles_) {
        titles_ = std::move(titles);
        rounds_->set_options(titles_);
    }
    rounds_->set_selected(
        static_cast<usize>(std::max<ssize>(0, std::ranges::find(rounds, round_, &QuizRound::id) - rounds.begin()) %
                           static_cast<ssize>(titles_.size())));
    rounds_->set_enabled(!rounds.empty());
    change_round_->set_enabled(round() != nullptr);
    new_round_->set_enabled(view_.night != 0);
    add_->set_enabled(round() != nullptr);
    if (music_ != nullptr) {
        music_->set_enabled(view_.night != 0);
    }
}

/// Shows the right answer to the host. Guests do not see this page.
void QuizPage::show_questions() {
    const s64 now = options_.now();
    std::vector<s64> ids;
    std::vector<std::vector<std::string>> rows;
    s64 rest_ms = 0;
    for (const QuizQuestion& q : view_.plan.questions_of(round_)) {
        ids.push_back(q.id);
        const auto right = static_cast<usize>(q.right);
        const std::string clip = clip_text(q.clip);
        rows.push_back({std::to_string(ids.size()), q.text,
                        clip.empty() ? (right < q.choices.size() ? q.choices[right] : "") : clip,
                        seconds_text(q.answer_ms), quiz_state_text(q, now)});
        if (q.state == QuizState::ready) {
            rest_ms += q.answer_ms + options_.times.show_ms + options_.times.ready_ms;
        }
    }
    questions_->set_rows(root_.context(), std::move(ids), std::move(rows));
    length_->set_text(rest_ms == 0 ? "" : "About " + std::to_string((rest_ms + 59'999) / 60'000) + " min to go");
    question_selected();
}

/// Shows the number of right answers with the number of questions that count.
void QuizPage::show_players() {
    std::vector<s64> ids;
    std::vector<std::vector<std::string>> rows;
    for (const venue::QuizPlace& p : view_.table.places) {
        ids.push_back(p.phone);
        rows.push_back({std::to_string(p.place), player_name(p),
                        std::to_string(p.right) + " of " + std::to_string(view_.table.questions), points_text(p.points),
                        moved_text(p.moved)});
    }
    players_->set_rows(root_.context(), std::move(ids), std::move(rows));
    block_->set_enabled(options_.block && players_->selected_id());
}

/// Runs at each tick, so it changes the texts and asks for a layout only when something is different.
void QuizPage::show_now() {
    const s64 now = options_.now();
    picture_ = quiz_picture(view_, now);
    screen_->set_question(picture_ ? picture_->question
                                   : ui::Question{"", "No question is on the screens", {}, {}, {}});
    screen_->set_time(picture_ ? picture_->time(now) : ui::QuestionTime{});

    const QuizQuestion* question = picture_ ? view_.on_screen(now) : nullptr;
    const QuizQuestion* asked = view_.plan.asked();
    const QuizPhase phase = asked != nullptr ? asked->phase(now) : QuizPhase::waiting;
    const bool open = phase == QuizPhase::open;
    const bool phones_off = options_.phones_on && !options_.phones_on();
    const bool has_next = view_.plan.next_in(round_) != nullptr;
    // All that the widgets below show, so that an equal state does no work.
    const std::string state = std::to_string(static_cast<int>(phase)) + (view_.hosting ? "h" : "") +
                              (view_.paused ? "p" : "") + (phones_off ? "o" : "") + (has_next ? "n" : "") +
                              std::to_string(question != nullptr ? question->id : 0) + "/" + std::to_string(round_) +
                              "/" + std::to_string(view_.table.places.size()) + [this] {
                                  std::string counts;
                                  for (const s64 count : view_.counts) {
                                      counts += "," + std::to_string(count);
                                  }
                                  return counts;
                              }();
    if (state == shown_state_) {
        return;
    }
    shown_state_ = state;

    s64 answered = 0;
    std::vector<s64> ids;
    std::vector<std::vector<std::string>> rows;
    if (question != nullptr) {
        for (usize i = 0; i < question->choices.size(); ++i) {
            const s64 count = i < view_.counts.size() ? view_.counts[i] : 0;
            answered += count;
            ids.push_back(static_cast<s64>(i));
            rows.push_back(
                {question->choices[i], static_cast<s64>(i) == question->right ? "Right" : "", std::to_string(count)});
        }
    }
    answers_->set_rows(root_.context(), std::move(ids), std::move(rows));
    answered_->set_text(question == nullptr ? "The screens show their usual pictures."
                        : answered == 1     ? "1 player answered."
                                            : std::to_string(answered) + " players answered.");
    main_->set_text(asked != nullptr ? "Show the answer now" : view_.hosting ? "Next question now" : "Start the round");
    main_->set_enabled(asked != nullptr ? phase != QuizPhase::get_ready : has_next);
    more_time_->set_enabled(open && view_.hosting);
    skip_->set_enabled(asked != nullptr);
    pause_->set_text(view_.paused ? "Go on with the quiz" : "Pause the quiz");
    pause_->set_enabled(view_.hosting);
    end_->set_enabled(view_.hosting);
    phones_->set_visible(phones_off);
    if (asked != nullptr && asked->round == round_) {
        show_questions();
    }
    question_selected();
    relayout();
}

/// A question that the guests saw does not change, and a question on the screens does not go away.
void QuizPage::question_selected() {
    const QuizQuestion* question = selected();
    const bool ready = question != nullptr && question->state == QuizState::ready;
    const bool asked = question != nullptr && question->state == QuizState::asked;
    change_->set_enabled(ready);
    remove_->set_enabled(question != nullptr && !asked);
    ask_->set_text(question == nullptr || ready || asked ? "Ask it now" : "Make it ready again");
    ask_->set_enabled(ready ? view_.plan.asked() == nullptr : question != nullptr && !asked);
    relayout();
}

/// The text of the button tells the action.
void QuizPage::main_action() {
    if (view_.plan.asked() != nullptr) {
        link_.show_answer();
    } else {
        link_.start(round_);
    }
}

/// show_rounds() selects a new round when it is in the view.
void QuizPage::edit_round(QuizRound round) {
    const bool is_new = round.id == 0;
    auto dialog = std::make_unique<app::FormDialog>(is_new ? "New round" : "Change the round");
    app::Form& form = dialog->form();
    auto& title = form.add_text("Name", round.title);
    auto& faster = form.add_check("A fast answer gets more points", round.faster_more);
    auto& zero = form.add_check("All the players start at zero", round.from_zero);
    dialog->on_save([=, this, &title, &faster, &zero]() mutable -> std::string {
        if (title.text().empty()) {
            return "Type a name.";
        }
        round.title = title.text();
        round.faster_more = faster.checked();
        round.from_zero = zero.checked();
        link_.edit([round, is_new](QuizStage& stage, venue::NightId& night) mutable -> Result<void> {
            if (!is_new) {
                return stage.store->set_round(round);
            }
            round.night = night;
            const auto added = stage.store->add_round(round, {});
            return added ? Result<void>{} : added.error();
        });
        rounds_before_ = is_new ? std::optional(view_.plan.rounds.size()) : std::nullopt;
        return {};
    });
    if (!is_new) {
        dialog->on_remove([this, id = round.id] {
            link_.edit([id](QuizStage& stage, venue::NightId& night) { return stage.store->remove_round(night, id); });
        });
    }
    open_dialog(std::move(dialog));
}

/// The store tests the question again.
void QuizPage::edit_question(QuizQuestion question) {
    auto dialog = std::make_unique<app::FormDialog>(question.id == 0 ? "New question" : "Change the question");
    const QuestionForm fields(dialog->form(), question);
    dialog->on_save([this, fields, question]() mutable -> std::string {
        if (std::string problem = fields.read(question, random_); !problem.empty()) {
            return problem;
        }
        link_.edit([question](QuizStage& stage, venue::NightId& night) mutable -> Result<void> {
            if (question.id != 0) {
                return stage.store->set_question(question);
            }
            question.night = night;
            const auto added = stage.store->add_question(question);
            return added ? Result<void>{} : added.error();
        });
        return {};
    });
    open_dialog(std::move(dialog));
}

/// A question that nobody saw goes away at once.
void QuizPage::ask_remove_question() {
    const QuizQuestion* question = selected();
    if (question == nullptr) {
        return;
    }
    const auto remove = [this, id = question->id] {
        link_.edit([id](QuizStage& stage, venue::NightId& night) { return stage.store->remove_question(night, id); });
    };
    if (question->state != QuizState::shown) {
        remove();
        return;
    }
    auto dialog = std::make_unique<app::FormDialog>("Remove this question?", 460.0F, "Remove");
    dialog->form().add_note("The points for this question go away too.").set_wrap(true);
    dialog->on_save([remove]() -> std::string {
        remove();
        return {};
    });
    open_dialog(std::move(dialog));
}

/// Leaves out the songs that are in the quiz of this night. With no round, it makes one.
void QuizPage::add_from_music() {
    const auto songs = options_.songs();
    venue::RoundOptions wanted;
    wanted.questions = music_questions;
    wanted.answer_ms = music_answer_ms_;
    wanted.kinds.clear();
    for (usize i = 0; i < kinds_.size(); ++i) {
        if (kinds_[i]) {
            wanted.kinds.push_back(static_cast<QuizKind>(i + 1));
        }
    }
    wanted.permits = [this](const venue::QuizSong& song) {
        return std::ranges::none_of(view_.plan.questions,
                                    [&song](const QuizQuestion& q) { return q.clip.track == song.track; });
    };
    auto questions = songs != nullptr && !wanted.kinds.empty()
                         ? venue::make_questions(*songs, wanted, static_cast<u32>(random_()))
                         : std::vector<QuizQuestion>{};
    if (questions.size() < music_questions) {
        show_notice(ui::NoticeKind::warning,
                    "There are not enough songs for " + std::to_string(music_questions) + " questions",
                    "The page added " + std::to_string(questions.size()) + ". Select more kinds of questions.");
    }
    if (questions.empty()) {
        return;
    }
    link_.edit(
        [round = round_, questions = std::move(questions)](QuizStage& stage, venue::NightId& night) -> Result<void> {
            if (round == 0) {
                QuizRound first;
                first.night = night;
                first.title = "Round 1";
                const auto added = stage.store->add_round(first, questions);
                return added ? Result<void>{} : added.error();
            }
            for (QuizQuestion question : questions) {
                question.night = night;
                question.round = round;
                if (const auto added = stage.store->add_question(question); !added) {
                    return added.error();
                }
            }
            return {};
        });
}

/// Keeps the ID, because the table can change while the dialog is open.
void QuizPage::ask_block() {
    const auto phone = players_->selected_id();
    const venue::QuizPlace* player = phone ? view_.table.of(*phone) : nullptr;
    if (player == nullptr) {
        return;
    }
    auto dialog = std::make_unique<app::FormDialog>("Remove " + player_name(*player) + "?", 460.0F, "Remove");
    dialog->form()
        .add_note(
            "The page blocks this phone for tonight. Its points, its messages and its song requests go away. "
            "Its songs to sing stay in the rotation.")
        .set_wrap(true);
    dialog->on_save([this, id = *phone, night = view_.night]() -> std::string {
        options_.block(night, id);
        return {};
    });
    open_dialog(std::move(dialog));
}

/// Finds the question by its ID.
const QuizQuestion* QuizPage::selected() const {
    const auto id = questions_->selected_id();
    return id ? view_.plan.question(*id) : nullptr;
}

}  // namespace dc::venue_ui
