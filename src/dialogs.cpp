#include "dialogs.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "talcite/box.hpp"
#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/share.hpp"
#include "talcite/skin.hpp"
#include "talcite/span.hpp"
#include "twa/help.hpp"
#include "twa/lang.hpp"
#include "twa/panels.hpp"
#include "twa/source.hpp"
#include "text.hpp"

// The small dialogs hand over their result like every window of twa: through `value()` and
// `changed()`, while the caller registers for the window's `CloseEvent`, as with `SearchDialog`,
// `LibraryDialog` and `CardDialog`. The dialogs take no callback, so anyone can learn how a dialog
// ended. The window keeps the hooks of all its listeners (`Hooked::keep`), the caller's listener of
// its closing among them, so each of them goes together with the window.
//
// The close is announced on the window before it leaves the tree (`Layer::closing`), so the
// caller's handler already sees the answer set. Esc closes without an answer and leaves
// `changed()` false. Button handlers reach the window through `this`: a button is a child of the
// window, so its handler cannot outlive the window. While closing, the window holds itself
// (`shared_from_this`), because once taken off the modal stack it could otherwise be destroyed in
// the middle of its own handler.
namespace twa::ui {

// A question with buttons, each with its label and hot key from `Lang` (the dialog section, by
// key), drawn in the error colors when the question warns (overwrite, removal, unsaved changes).
// `value()` is the key of the button picked.
//
// The first button is the answer Enter gives, since the focus starts on it, and it carries the
// same mark as OK in a form ([< Yes >]), so a question shows what Enter does just like a form.
Question::Question(std::string title, std::string said, bool alarming, const std::vector<const char*>& keys)
    : Hooked<talcite::ui::Message>(std::move(title), std::move(said), unboxed) {
    if (alarming) role("twa.error");

    for (const char* key : keys) {
        const std::shared_ptr<talcite::ui::Button> made = buttoned(*this, key);

        made->primary(buttons().many() == 1);

        keep(made->on<talcite::ui::PickEvent>([this, key](talcite::ui::PickEvent&) {
            const auto kept = shared_from_this();

            value_ = key;
            changed_ = true;

            close();

            return true;
        }));
    }

    keep(escapable(*this));
}

// A window with a single field: F7 (directory name), F5 and F6 (destination), go to line, open a
// file, questions of the user menu. Enter in the field means OK. As in Midnight Commander, an empty
// text is no answer: the window closes and `changed()` stays false.
Prompt::Prompt(std::string title, const std::string& prompt, const std::string& given)
    : Hooked<talcite::ui::Form>(std::move(title)), field_(std::make_shared<talcite::ui::Field>(50, given)) {
    Okayed buttons = okayed(*this, Lang::instance());

    keep(std::move(buttons.heard));

    body()->children().add(std::make_shared<talcite::ui::Span>(prompt));
    body()->children().add(field_);

    keep(buttons.ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto kept = shared_from_this();

        value_ = field_->text();
        changed_ = !value_.empty();

        close();

        return true;
    }));
}

// A sentence under the field, in the hint color and wrapped to the window: what the answer will
// lead to.
void Prompt::hinted(const std::string& text) {
    const auto hint = std::make_shared<talcite::ui::Span>(text);

    hint->role("twa.hint");
    hint->wrapped(true);
    body()->children().add(hint);
}

// The "go to" window: one field with a history, the places typed most recently under the arrow,
// newest on top, like the field histories of Midnight Commander. The field starts with the active
// panel's directory so it can be corrected instead of typed anew. The answer is text; the screen
// turns it into a path, because only the screen knows what a relative path is relative to.
Destination::Destination(std::string title, const std::string& prompt, const std::string& given,
                         const std::vector<std::filesystem::path>& history)
    : Hooked<talcite::ui::Form>(std::move(title)), field_(std::make_shared<talcite::ui::HistoryField>(50, given)) {
    for (const std::filesystem::path& one : history) field_->options().add(talcite::fs::to_string(one));

    Okayed buttons = okayed(*this, Lang::instance());

    keep(std::move(buttons.heard));

    body()->children().add(std::make_shared<talcite::ui::Span>(prompt));
    body()->children().add(field_);

    keep(buttons.ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto kept = shared_from_this();

        value_ = field_->text();
        changed_ = !value_.empty();

        close();

        return true;
    }));
}

// The pattern window. Filter, Select and Unselect in Midnight Commander are this same window: a
// field for the pattern (`*`, `?`, `[…]`) under its label, as in F5 and F7, the switches Files only
// and Case sensitive, OK and Cancel. Enter in the field means OK.
Pattern::Pattern(std::string title, const Filter& given)
    : Hooked<talcite::ui::Form>(std::move(title)), field_(std::make_shared<talcite::ui::Field>(40, given.pattern)) {
    const Lang& said = Lang::instance();
    Okayed buttons = okayed(*this, said);

    keep(std::move(buttons.heard));

    only_ = ticked(said, "filter", "only", given.only);
    exact_ = ticked(said, "filter", "exact", given.exact);

    body()->children().add(std::make_shared<talcite::ui::Span>(said.get("filter", "pattern")));
    body()->children().add(field_);
    body()->children().add(only_);
    body()->children().add(exact_);

    keep(buttons.ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto kept = shared_from_this();

        value_.pattern = field_->text();
        value_.only = only_->ticked();
        value_.exact = exact_->ticked();
        changed_ = true;

        close();

        return true;
    }));
}

// The question asked before tidying up without the plan window: how many certain items will be
// carried out, the Don't ask again for this library switch, and three answers: Carry out (`true`),
// Show the plan (`false`), Cancel and Esc (empty). The window only asks; storing the consent in
// library.json and carrying the plan out belong to the screen.
Unshown::Unshown(std::string title, std::size_t many) : Hooked<talcite::ui::Form>(std::move(title)) {
    const Lang& said = Lang::instance();

    never_ = ticked(said, "alone", "never", false);

    body()->children().add(std::make_shared<talcite::ui::Span>(filled(said.get("alone", "ask"), {std::to_string(many)})));
    body()->children().add(std::make_shared<talcite::ui::Span>(std::string{" "}));
    body()->children().add(never_);

    // Labels and hot keys come from the alone section; Cancel comes from the shared dialog
    // section. Carry out is the primary button, so Enter presses it.
    const auto button = [this, &said](const char* section, const char* key) {
        const auto made = buttons().add(said.get(section, key, "text"));

        std::size_t at = 0;

        if (const std::string& letter = said.get(section, key, "key"); !letter.empty())
            made->keys().add(talcite::ui::Key{talcite::utf8::decode(letter, at)});

        return made;
    };

    const auto run = button("alone", "run");
    const auto show = button("alone", "show");
    const auto cancel = button("dialog", "cancel");

    run->primary(true);

    for (const auto& [one, given] : {std::pair{run, std::optional<bool>{true}}, std::pair{show, std::optional<bool>{false}},
                                     std::pair{cancel, std::optional<bool>{}}}) {
        keep(one->on<talcite::ui::PickEvent>([this, given](talcite::ui::PickEvent&) {
            const auto kept = shared_from_this();

            answer_ = given;

            close();

            return true;
        }));
    }

    keep(escapable(*this));
}

// Whether the user ticked Don't ask again for this library.
bool Unshown::never() const { return never_->ticked(); }

// The login to a network share: user, masked password and, where the system can keep credentials,
// Remember in the system, off by default. The window does not connect; it hands the login over once
// (`taken`), and the password leaves the field as soon as OK is pressed, so it does not stay in the
// window.
ShareLogin::ShareLogin(const std::string& address, const std::string& user, bool rememberable,
                       const std::string& trouble)
    : Hooked<talcite::ui::Form>(Lang::instance().get("share", "login", "title")),
      user_(std::make_shared<talcite::ui::Field>(40, user)),
      password_(std::make_shared<talcite::ui::Field>(40)) {
    const Lang& said = Lang::instance();
    Okayed buttons = okayed(*this, said);

    keep(std::move(buttons.heard));

    password_->concealed(true);

    body()->children().add(std::make_shared<talcite::ui::Span>(filled(said.get("share", "login", "asks"), {address})));

    // The refusal of the previous attempt stands above the fields in the error colors: after a
    // wrong password the same window comes back.
    if (!trouble.empty()) {
        const auto told = std::make_shared<talcite::ui::Span>(trouble);

        told->role("twa.error");

        body()->children().add(told);
    }

    body()->children().add(std::make_shared<talcite::ui::Span>(said.get("share", "login", "user")));
    body()->children().add(user_);
    body()->children().add(std::make_shared<talcite::ui::Span>(said.get("share", "login", "password")));
    body()->children().add(password_);

    if (rememberable) {
        remember_ = ticked(said, "share", "remember", false);

        body()->children().add(remember_);
    }

    keep(buttons.ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto kept = shared_from_this();

        login_ = Login{user_->text(), password_->text(), remember_ != nullptr && remember_->ticked()};

        password_->text(std::string{});

        close();

        return true;
    }));
}

// Wipes a password that was never taken, so it does not linger in freed memory.
ShareLogin::~ShareLogin() {
    if (login_) talcite::fs::wiped(login_->password);
}

// Hands over the login once; later calls, and calls after a cancel, return nothing.
std::optional<Login> ShareLogin::taken() {
    std::optional<Login> made = std::move(login_);

    login_.reset();

    return made;
}

// The parts of dialogs shared by the screens: messages, a button from `Lang`, closing on Esc, a
// form with OK and Cancel, a switch. Everything takes the modal stack (`Modals&`), not the screen:
// a window only needs somewhere to be placed.

// The "Sources:" line next to a suggestion, in the candidates window and in the card: every source
// that contributed to it, by its name from `Lang` and the address of its entry, in the order of the
// settings. Empty when no source contributed.
std::string credited(const std::vector<shelf::Origin>& from, const Lang& said) {
    std::string listed;

    for (const shelf::Origin& one : from) {
        if (!listed.empty()) listed += " · ";

        listed += said.get("sources", one.source);

        if (!one.address.empty()) listed += " " + one.address;
    }

    return listed.empty() ? std::string{} : filled(said.get("card", "whence"), {listed});
}

// The details of a candidate as one text, for the candidates window and the plan window: direction
// and running time on the first line, the sources with their addresses below it, and the outline
// (or the plot) below those. The sources come before the outline, because the outline can be longer
// than the room under the details.
std::string outlined(const shelf::Candidate& one, const shelf::Search& search, const Lang& said) {
    const shelf::Card& card = one.card;

    std::string head;

    if (const auto* directors = card.description.get<std::vector<std::string>>(shelf::Trait::director);
        directors != nullptr && !directors->empty()) {
        std::string names;

        for (const std::string& one : *directors) names += (names.empty() ? "" : ", ") + one;

        head = filled(said.get("candidates", "directed"), {names});
    }

    if (const auto* runtime = card.description.get<std::chrono::minutes>(shelf::Trait::runtime)) {
        if (!head.empty()) head += "  ·  ";

        head += filled(said.get("candidates", "minutes"), {std::to_string(runtime->count())});
    }

    std::string story;

    if (const auto* outline = card.description.get<std::string>(shelf::Trait::outline); outline != nullptr && !outline->empty())
        story = *outline;
    else if (const auto* plot = card.description.get<std::string>(shelf::Trait::plot))
        story = *plot;

    std::string made = head;

    for (const std::string& line : {credited(shelf::origins(search, one), said), story}) {
        if (line.empty()) continue;

        if (!made.empty()) made += "\n";

        made += line;
    }

    return made;
}

// The `Lang` key of a confidence level, under "plan" "confidence" for its word and under
// "twa.confidence." for its colors in the skin.
const char* confident(shelf::Confidence level) {
    switch (level) {
        case shelf::Confidence::full: return "full";
        case shelf::Confidence::high: return "high";
        case shelf::Confidence::medium: return "medium";
        case shelf::Confidence::low: return "low";
        case shelf::Confidence::minimal: return "minimal";
    }

    return "minimal";
}

// The years a year field gives: none for an empty field, the year for a number, and nothing at all
// for text that is not a number, which the window refuses with a sentence.
std::optional<shelf::Years> years_in(std::string_view text) {
    shelf::Years made;

    if (text.empty()) return made;

    int number = 0;

    const auto [end, why] = std::from_chars(text.data(), text.data() + text.size(), number);

    if (why != std::errc{} || end != text.data() + text.size()) return std::nullopt;

    made.from = number;

    return made;
}

// A trouble with a source in one sentence, for the candidates window and the card. It names no
// source, because a search asks all of them at once. A refused TLS handshake with a known reason
// names the server, and that points to the source.
std::string troubled(const std::exception& why, const Lang& said) {
    if (const talcite::net::TlsTrouble* tls = shelf::insecure(why)) return handshaken(tls->why(), tls->host(), said);

    const auto* trouble = dynamic_cast<const shelf::SourceTrouble*>(&why);

    if (trouble == nullptr) return said.get("candidates", "hitch", "broken");

    switch (trouble->why()) {
        case shelf::SourceTrouble::Why::keyless: return said.get("candidates", "hitch", "keyless");
        case shelf::SourceTrouble::Why::refused: return said.get("candidates", "hitch", "refused");
        case shelf::SourceTrouble::Why::broken: break;
    }

    return said.get("candidates", "hitch", "broken");
}

// A refused TLS handshake in one sentence with the server's name, used when the adapter recognized
// the reason. The keys of the handshake section in `Lang`: no common ciphers or versions, an
// untrusted issuer (on older Windows usually missing current root certificates), an expired
// certificate, a certificate for another name. The "other" reason never arrives here: `insecure`
// filters it out, and such a trouble is told with the plain sentence about a source that does not
// answer.
std::string handshaken(talcite::net::TlsTrouble::Why why, const std::string& host, const Lang& said) {
    using Why = talcite::net::TlsTrouble::Why;

    const char* key = why == Why::ciphers     ? "ciphers"
                      : why == Why::untrusted ? "untrusted"
                      : why == Why::expired   ? "expired"
                                              : "misnamed";

    return filled(said.get("handshake", key), {host});
}

// A trouble to show as it is: a refused handshake with a known reason as a sentence from `Lang`,
// anything else as the exception's own text.
std::string explained(const std::exception& why, const Lang& said) {
    if (const talcite::net::TlsTrouble* tls = shelf::insecure(why)) return handshaken(tls->why(), tls->host(), said);

    return why.what();
}

// The modal stack the window stands in, or null. A window opened from a window (candidates from the
// plan and from the card) goes on top of it.
talcite::ui::Modals* layered(talcite::ui::Node& one) {
    for (talcite::ui::Node* up = one.parent(); up != nullptr; up = up->parent())
        if (auto* found = dynamic_cast<talcite::ui::Modals*>(up)) return found;

    return nullptr;
}

// F1 in the window opens the help at the window's own chapter, above the window; closing the help
// returns to the window. The panel keys in it come from the panel screen the window stands on. The
// window keeps the hook.
talcite::ui::Hook helpful(talcite::ui::Modal& one, std::string section) {
    return one.on<talcite::ui::KeyEvent>([&one, section](talcite::ui::KeyEvent& what) {
        if (what.key().code() != talcite::ui::Code::f1) return false;

        const auto* panels = dynamic_cast<const Panels*>(one.root());

        if (talcite::ui::Modals* modals = layered(one))
            modals->open(std::make_shared<Help>(section, panels != nullptr ? panels->shortcuts() : Shortcuts::built()));

        return true;
    });
}

// Esc closes every window of ours. This is a rule of twa, not of talcite: the library leaves Escape
// to the caller, together with the default button, so that a window with something to lose can ask
// first. None of ours has, so one handler serves them all. The handler hangs on the window itself
// and cannot outlive it, so a reference is enough; while closing, the window holds itself. The
// window keeps the hook.
talcite::ui::Hook escapable(talcite::ui::Modal& one) {
    return one.on<talcite::ui::KeyEvent>([&one](talcite::ui::KeyEvent& what) {
        if (what.key().code() != talcite::ui::Code::escape) return false;

        const auto kept = one.shared_from_this();

        one.close();

        return true;
    });
}

// A message window opened on the modal stack: the title, the text and an OK button, in the given
// role (an error message, as in Midnight Commander, uses `twa.error`). Like every message of twa it
// uses the `unboxed` shape: text and buttons stand directly in the window's frame, centered, as in
// forms, so that messages and forms look alike. The button, Enter on the button and Esc close it;
// the closing is done by the handler, because a message does not leave the screen by itself. The
// handler holds a weak pointer, since a strong one would make a cycle: the window holds the button
// and the button holds the handler. The part of an error that says what happened does not go
// through `Lang`: it is the exception's `what()`, in English, so that whoever the user shows it to
// can read it.
std::shared_ptr<Hooked<talcite::ui::Message>> noted(talcite::ui::Modals& modals, const std::string& title,
                                                    const std::string& said, const char* role) {
    const Lang& told = Lang::instance();

    const auto one = std::make_shared<Hooked<talcite::ui::Message>>(title, said, unboxed);

    if (role != nullptr) one->role(role);

    const std::weak_ptr<talcite::ui::Message> weak = one;

    one->keep(one->buttons().add(told.get("error", "ok"))->on<talcite::ui::PickEvent>([weak](talcite::ui::PickEvent&) {
        if (const auto kept = weak.lock()) kept->close();

        return true;
    }));

    one->keep(escapable(*one));

    modals.open(one);

    return one;
}

// A large window leaves the menu line and the key bar visible: the card, the plan and the history,
// with content filling the screen, cover neither. The window asks for its size with a room two
// lines lower than the screen; the modal stack measures the room from the screen, so the answer is
// the same on every ask. On a very small screen the content wins over the margin: when fewer than
// ten lines would remain, the window takes the whole room.
void spare(talcite::ui::Modal& one) {
    if (one.children().empty()) return;

    const std::shared_ptr<talcite::ui::Node> inside = one.children()[0];
    const std::weak_ptr<talcite::ui::Node> weak = inside;

    one.children().clear();

    const auto box = std::make_shared<talcite::ui::Box>([weak](talcite::ui::Size room) {
        const talcite::ui::Size less{room.wide, room.high - 2 >= 10 ? room.high - 2 : room.high};
        const auto kept = weak.lock();

        return kept ? kept->wants(less) : less;
    });

    box->children().add(inside);
    one.children().add(box);
}

// Centers its child horizontally, for a row of buttons in a window that is not a talcite form,
// just as a talcite form does: the child gets as much width as it wants and stands in the middle
// of what is left.
talcite::View Centered::paint(talcite::ui::Size given, talcite::ui::Area seen) {
    talcite::View made{seen.size};

    made.clear({{0, 0}, seen.size});

    if (children().empty()) return made;

    const talcite::ui::Size wants = children().front()->wants(given);
    const int wide = std::clamp(wants.wide, 0, given.wide);

    const talcite::ui::Area where{{std::max((given.wide - wide) / 2, 0), 0}, {wide, given.high}};
    const talcite::ui::Area part = talcite::ui::Area::crossed(seen, where);

    made.draw(children().front()->render(where, part - where.at), part.at - seen.at);

    return made;
}

// A field with a word inside it while it is empty, such as "Find…": the word says what the field is
// for, where a label beside it would take a column. It stays while the field has the focus, past
// the cursor, which waits at the field's first cell, and goes with the first letter typed.
Prompted::Prompted(std::shared_ptr<talcite::ui::Field> field, std::string word) : field_(std::move(field)), word_(std::move(word)) {
    children().add(field_);
}

// Whether the word stands in the field: it is empty.
bool Prompted::prompting() const { return field_->text().empty(); }

// The field, and the word over it in the style of the field's suggestion while it is empty, a cell
// from its left edge, past the cursor.
talcite::View Prompted::paint(talcite::ui::Size given, talcite::ui::Area seen) {
    talcite::View made = talcite::ui::Node::paint(given, seen);

    if (!prompting() || given.wide <= 1) return made;

    const talcite::ui::Skin& how = skin();
    const talcite::Style look = talcite::Style::merge(how.style(field_->role()), how.style(field_->role() + ".guess"));

    made.put({1 - seen.at.x, -seen.at.y}, cut_to(word_, given.wide - 1, how.glyph("talcite.elide")), look);

    return made;
}

// An error message with the Error title and the error colors.
std::shared_ptr<Hooked<talcite::ui::Message>> failed(talcite::ui::Modals& modals, const std::string& said) {
    return noted(modals, Lang::instance().get("error", "title"), said, "twa.error");
}

// A message button with its label and hot key from the dialog section of `Lang`, by key. It gets no
// action: whoever placed it registers for its `PickEvent`. For a button from any other section of
// `Lang`, of a message or of a form, the header offers `buttoned_as`.
std::shared_ptr<talcite::ui::Button> buttoned(talcite::ui::Message& one, const char* key) {
    const Lang& told = Lang::instance();

    const std::shared_ptr<talcite::ui::Button> made = one.buttons().add(told.get("dialog", key, "text"));

    std::size_t at = 0;

    const std::string& letter = told.get("dialog", key, "key");

    if (!letter.empty()) made->keys().add(talcite::ui::Key{talcite::utf8::decode(letter, at)});

    return made;
}

// Adds OK and Cancel to a form. The talcite `Form` gives the title, the content slot and the row of
// buttons; this adds what is ours: button labels from `Lang`, OK as the primary button, Cancel and
// Esc closing the form, and Enter in a field pressing OK. The caller adds the content to `body()`
// and hangs the action on `ok`; closing after OK is also the caller's job, because only the caller
// knows whether the action succeeded. `okayed` adds the buttons to a form that already exists, also
// to a window that is itself a form (`Prompt`, `Pattern`). The handlers hang on the form or on its
// button, so they cannot outlive the form and a reference is enough. Their hooks come back in
// `heard`, for the form to keep.
//
// talcite announces Enter in a field as a `SubmitEvent`, and the event bubbles up, so one handler
// on the form covers every field the window has. A field does not know the button, but the form
// does. Enter on a focused button is taken by the button itself, so no `SubmitEvent` arises then.
Okayed okayed(talcite::ui::Form& form, const Lang& said) {
    Okayed made;

    made.ok = form.buttons().add(said.get("dialog", "ok", "text"));
    made.cancel = form.buttons().add(said.get("dialog", "cancel", "text"));

    for (const auto& [button, key] : {std::pair{made.ok, "ok"}, std::pair{made.cancel, "cancel"}}) {
        std::size_t at = 0;

        const std::string& letter = said.get("dialog", key, "key");

        if (!letter.empty()) button->keys().add(talcite::ui::Key{talcite::utf8::decode(letter, at)});
    }

    made.ok->primary(true);

    made.heard.push_back(form.on<talcite::ui::SubmitEvent>([&ok = *made.ok](talcite::ui::SubmitEvent&) {
        ok.pick();

        return true;
    }));

    made.heard.push_back(made.cancel->on<talcite::ui::PickEvent>([&form](talcite::ui::PickEvent&) {
        const auto kept = form.shared_from_this();

        form.close();

        return true;
    }));

    made.heard.push_back(escapable(form));

    return made;
}

// A new, empty form with the given title and OK and Cancel already in place. The form keeps the
// hooks of its buttons, and the caller's too.
Boxed boxed(const Lang& said, const std::string& title) {
    Boxed made;

    made.form = std::make_shared<Hooked<talcite::ui::Form>>(title);

    Okayed buttons = okayed(*made.form, said);

    made.form->keep(std::move(buttons.heard));

    made.ok = buttons.ok;
    made.cancel = buttons.cancel;

    return made;
}

// A switch with its label and hot key from `Lang` (for example `sort.reverse.text` and
// `sort.reverse.key`).
std::shared_ptr<talcite::ui::Tick> ticked(const Lang& said, const char* section, const char* key, bool on) {
    const auto made = std::make_shared<talcite::ui::Tick>(said.get(section, key, "text"), on);

    std::size_t at = 0;

    const std::string& letter = said.get(section, key, "key");

    if (!letter.empty()) made->keys().add(talcite::ui::Key{talcite::utf8::decode(letter, at)});

    return made;
}

}
