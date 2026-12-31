// SPDX-License-Identifier: GPL-3.0-or-later
// The script of the guest page. It reads the state every few seconds, and sends the actions of the guest. All the texts
// of other persons go into the page with textContent, so they cannot add code.
"use strict";

const base = "/tonight";
const pollMs = 5000;
const quizPollMs = 1000; // During a quiz, so that the phones follow the host.
const element = (id) => document.getElementById(id);

const tabNames = { songs: "Songs", singing: "Sing", messages: "Message", quiz: "Quiz", played: "Played" };
let state = null; // The last state from the server.
let tab = null; // The part that shows.
let afterName = null; // The action that waits for a name.
let quizTimer = 0; // The next read of the state for the quiz.
let quizEnds = 0; // When the time to answer is over, on the clock of the phone.
let hadQuiz = false; // The last state had a quiz.
let searchNumber = 0; // The last search, so that an old answer does not replace a new one.

// Gives a waiting time in words.
function minutes(ms) {
  const n = Math.max(1, Math.round(ms / 60000));
  return n < 90 ? `${n} min` : `${Math.round(n / 60)} hours`;
}

// Gives the text for an answer of the server.
function answerText(answer, wait) {
  const later = wait > 0 ? ` Try again in ${minutes(wait)}.` : "";
  const part = { singing: "Your song is in the list.", messages: "The staff has your message." };
  if (tab === "quiz" && answer === "already") return "Your first answer counts.";
  if (tab === "quiz" && answer === "closed") return "The time is over.";
  if (tab === "quiz" && answer === "not_in_list") return "This question is over.";
  switch (answer) {
    case "done": return part[tab] || "The DJ has your song.";
    case "voted": return "Your vote is in.";
    case "already": return "You already have this song in the list.";
    case "closed": return "This is closed now.";
    case "blocked": return "This phone cannot send more tonight. Speak to the staff.";
    case "bad_name": return "Use a different name.";
    case "bad_text": return "Write a shorter message.";
    case "not_in_list": return "This song is not available now.";
    case "too_many": return `You reached the limit.${later || " Try again later."}`;
    case "played_recently": return `This song played a short time ago.${later}`;
    case "declined": return `The DJ cannot play this song now.${later}`;
    default: return "That did not work. Try again.";
  }
}

// Shows a notice, or hides it when there is no text.
function notice(text, bad = false) {
  const box = element("notice");
  box.textContent = text;
  box.classList.toggle("bad", bad);
  box.hidden = !text;
}

// Sends a request and gives the JSON answer.
async function call(method, path, body) {
  const options = { method, credentials: "same-origin" };
  if (body) {
    options.headers = { "Content-Type": "application/json" };
    options.body = JSON.stringify(body);
  }
  const reply = await fetch(base + path, options);
  if (!reply.ok) throw new Error(String(reply.status));
  return reply.json();
}

// Does an action of the guest. When the server needs a name, the action waits for it.
async function act(method, path, body) {
  try {
    const { answer, wait_ms: wait } = await call(method, path, body);
    if (answer === "name_needed") {
      afterName = () => act(method, path, body);
      element("name-form").hidden = false;
      element("name").focus();
      return false;
    }
    const good = answer === "done" || answer === "voted";
    // The quiz tells it below the answers, where it does not move the buttons.
    if (path === "/quiz" && good) notice("");
    else notice(method === "DELETE" && good ? "Your song is out of the list." : answerText(answer, wait), !good);
    await refresh();
    return good;
  } catch {
    notice("That did not work. Try again.", true);
    return false;
  }
}

// Makes one row of a list, with an optional button.
function row(title, sub, button) {
  const item = document.createElement("li");
  const text = document.createElement("div");
  for (const [kind, value] of [["title", title], ["sub", sub]]) {
    const line = document.createElement("div");
    line.className = kind;
    line.textContent = value;
    text.append(line);
  }
  item.append(text);
  if (button) {
    const control = document.createElement("button");
    control.type = "button";
    control.textContent = button.text;
    control.setAttribute("aria-label", `${button.text}: ${title}`);
    if (button.pressed !== undefined) control.setAttribute("aria-pressed", String(button.pressed));
    control.disabled = Boolean(button.pressed);
    control.addEventListener("click", async () => {
      control.disabled = true;
      await button.run();
      control.disabled = Boolean(button.pressed);
    });
    item.append(control);
  }
  return item;
}

// Replaces the rows of a list only when the data changed, so that the focus stays on its button.
function fill(id, data, make) {
  const list = element(id);
  const text = JSON.stringify(data);
  if (list.dataset.shown === text) return;
  list.dataset.shown = text;
  list.replaceChildren(...data.map(make));
}

// Shows the song that plays, or the turn of the guest.
function showNow() {
  const turn = state.turns[0];
  const now = state.now;
  element("now-label").textContent = turn ? "Your turn" : "Now playing";
  if (turn) {
    element("now-title").textContent = turn.place === 1 ? "You are next" : `You are number ${turn.place}, about ${minutes(turn.wait_ms)}`;
    element("now-sub").textContent = turn.in_time ? turn.title : `${turn.title}. There may be no time left tonight.`;
  } else {
    element("now-title").textContent = now ? now.title : "No song plays now";
    element("now-sub").textContent = now ? [now.artist, now.by].filter(Boolean).join(" · ") : "";
  }
}

// Shows the buttons of the parts that the venue uses.
function showTabs() {
  const has = (name) => name === "played" || (name === "quiz" ? Boolean(state.quiz) : state.parts[name].on);
  const parts = Object.keys(tabNames).filter(has);
  // A new quiz opens its part, but not while the guest types.
  const typing = document.activeElement.matches("input, textarea") && document.activeElement.value !== "";
  if (state.quiz && !hadQuiz && !typing) tab = "quiz";
  hadQuiz = Boolean(state.quiz);
  if (!parts.includes(tab)) tab = parts.find((name) => name !== "played" && name !== "quiz" && state.parts[name].open) || parts[0];
  const key = JSON.stringify([parts, tab]);
  const nav = element("tabs");
  if (nav.dataset.shown !== key) {
    nav.dataset.shown = key;
    nav.replaceChildren(...parts.map((name) => {
      const button = document.createElement("button");
      button.type = "button";
      button.setAttribute("role", "tab");
      button.setAttribute("aria-selected", String(name === tab));
      button.textContent = tabNames[name];
      button.addEventListener("click", () => {
        tab = name;
        notice("");
        show();
        search();
      });
      return button;
    }));
  }
}

// Shows the time that is left to answer.
function showQuizTime() {
  const quiz = state && state.quiz;
  element("quiz-time").value = quiz && quiz.phase === "open" ? Math.max(0, (quizEnds - performance.now()) / quiz.time_ms) : 0;
}

// Gives the text below the answers.
function quizResult(quiz) {
  if (quiz.phase === "ready") return "Get ready.";
  if (quiz.phase === "open") return quiz.mine === null ? "" : "Your answer is in.";
  if (quiz.phase === "time_up") return quiz.mine === null ? "The time is over." : "The time is over. Wait for the answer.";
  if (quiz.mine === null) return `The answer is ${quiz.choices[quiz.right]}.`;
  return quiz.mine === quiz.right ? `Right! ${quiz.gained} points.` : `No, it is ${quiz.choices[quiz.right]}.`;
}

// Shows the question with a button for each answer.
function showQuiz() {
  const quiz = state.quiz;
  element("quiz").hidden = tab !== "quiz" || !quiz;
  if (!quiz) return;
  element("quiz-label").textContent = `Question ${quiz.number} of ${quiz.of}`;
  element("quiz-text").textContent = quiz.text || "The next question starts soon";
  element("quiz-time").hidden = quiz.phase !== "open";
  element("quiz-result").textContent = quizResult(quiz);
  element("quiz-points").textContent = quiz.place > 0
    ? `You have ${quiz.points} points. Place ${quiz.place} of ${quiz.players}.` : "";
  showQuizTime();
  const box = element("quiz-choices");
  const shown = JSON.stringify([quiz.id, quiz.phase, quiz.mine]);
  if (box.dataset.shown !== shown) {
    box.dataset.shown = shown;
    box.replaceChildren(...(quiz.choices || []).map((text, index) => {
      const button = document.createElement("button");
      button.type = "button";
      button.textContent = text;
      button.className = `choice-${index}`;
      button.setAttribute("aria-pressed", String(index === quiz.mine));
      button.disabled = quiz.phase !== "open" || quiz.mine !== null;
      if (quiz.phase === "shown") {
        button.classList.toggle("right", index === quiz.right);
        if (index === quiz.right) button.setAttribute("aria-label", `${text}, the right answer`);
      }
      button.addEventListener("click", async () => {
        for (const other of box.children) other.disabled = true;
        // The buttons come back when the answer did not arrive.
        if (!await act("POST", "/quiz", { question: quiz.id, choice: index })) {
          delete box.dataset.shown;
          showQuiz();
        }
      });
      return button;
    }));
  }
  // A guest gives the name before the question, so that it costs no time.
  if (tab === "quiz" && state.ask_name && !state.name && !state.blocked) element("name-form").hidden = false;
}

// Reads the state again when the question changes for all the phones. The small delay at random keeps the phones apart.
function planQuiz() {
  clearTimeout(quizTimer);
  const quiz = state.quiz;
  if (!quiz) return;
  if (quiz.phase === "open") quizEnds = performance.now() + quiz.left_ms;
  const next = quiz.phase === "ready" ? quiz.starts_in_ms : quizPollMs;
  quizTimer = setTimeout(() => { if (!document.hidden) refresh(); }, Math.min(next, quizPollMs) + Math.random() * 100);
}

// Shows the complete state.
function show() {
  document.title = `${state.venue} tonight`;
  document.documentElement.style.setProperty("--accent", state.accent);
  element("venue").textContent = state.venue;
  showNow();
  showTabs();
  const isFind = tab === "songs" || tab === "singing";
  element("find").hidden = !isFind;
  element("message-form").hidden = tab !== "messages";
  showQuiz();
  element("played").hidden = tab !== "played";
  element("requests-box").hidden = tab !== "songs" || state.requests.length === 0;
  element("turns-box").hidden = tab !== "singing" || state.turns.length === 0;
  fill("requests", state.requests, (r) => row(r.title, [r.artist, r.votes === 1 ? "1 vote" : `${r.votes} votes`].filter(Boolean).join(" · "), {
    text: r.voted ? "Voted" : "Vote", pressed: r.voted, run: () => act("POST", "/votes", { request: r.id }) }));
  // The minutes change all the time, so the list keeps only the place.
  fill("turns", state.turns.map((t) => ({ id: t.id, title: t.title, place: t.place })), (t) => row(t.title, `Number ${t.place} in the list`, {
    text: "Remove", run: () => act("DELETE", `/singing/${t.id}`) }));
  fill("played-list", state.played, (p) => row(p.title, [new Date(p.at_ms).toLocaleTimeString([], { hour: "2-digit", minute: "2-digit" }), p.artist, p.by].filter(Boolean).join(" · ")));
}

// Reads the state.
async function refresh() {
  try {
    state = await call("GET", "/state");
    element("offline").hidden = true;
    planQuiz();
    show();
  } catch {
    element("offline").hidden = false;
  }
}

// Finds songs for the text of the guest.
async function search() {
  if (tab !== "songs" && tab !== "singing") return;
  const number = ++searchNumber;
  const part = tab;
  const text = element("search").value;
  try {
    const { songs } = await call("GET", `/songs?part=${part}&find=${encodeURIComponent(text)}`);
    if (number !== searchNumber) return;
    fill("songs", songs.map((s) => ({ ...s, part })), (s) => row(s.title, s.artist, {
      text: part === "singing" ? "Sing it" : "Ask", run: () => act("POST", `/${part}`, { track: s.track }) }));
    if (songs.length === 0) element("songs").replaceChildren(row("No song found", "Try a different word."));
  } catch {
    element("offline").hidden = false;
  }
}

let typing = 0;
element("search").addEventListener("input", () => {
  clearTimeout(typing);
  typing = setTimeout(search, 200);
});

element("name-form").addEventListener("submit", async (event) => {
  event.preventDefault();
  try {
    const { answer, wait_ms: wait } = await call("POST", "/name", { name: element("name").value });
    if (answer !== "done") {
      notice(answerText(answer, wait), true);
      return;
    }
    element("name-form").hidden = true;
    const next = afterName;
    afterName = null;
    if (next) await next();
  } catch {
    notice("That did not work. Try again.", true);
  }
});

element("message-form").addEventListener("submit", async (event) => {
  event.preventDefault();
  if (await act("POST", "/messages", { text: element("message").value })) element("message").value = "";
});

setInterval(showQuizTime, 200);
// A page in the background does not ask, so that the phone saves its battery.
setInterval(() => { if (!document.hidden) refresh(); }, pollMs);
document.addEventListener("visibilitychange", () => { if (!document.hidden) refresh(); });
refresh().then(search);
