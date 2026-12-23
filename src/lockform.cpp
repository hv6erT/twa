#include "lockform.hpp"

#include <algorithm>
#include <optional>
#include <string_view>

#include "tal/crypto.hpp"
#include "tal/key.hpp"
#include "tal/layout.hpp"
#include "tal/text.hpp"

#include "forms.hpp"
#include "said.hpp"

namespace twa {

namespace {

// A way to encrypt by its name, which no language changes.
std::string way_named(tal::archive::Encryption one) { return one == tal::archive::Encryption::zipcrypto ? "ZipCrypto" : "AES-256"; }

}

// The window of packing with a password (in the class "locking"): the archive `archive` and what
// goes into it (`held`), the ways to encrypt it (`ways`, the first chosen) with a note under them
// or, for a format that hides the names of what it holds (`hides_names`), a box that hides them,
// ticked at first; then the password twice, hidden as it is typed ("Show" shows both). "Pack"
// (Enter) tells `LockGiven` and closes the window, and stays off, the reason said under the second
// field, until both hold the same password (`weigh`); Enter in the first field goes to the second
// while that one is empty.
LockForm::LockForm(std::string archive, std::string held, std::vector<tal::archive::Encryption> ways, bool hides_names) : Form(said::archive::lock_title()), ways_(std::move(ways)) {
    add_class("locking");

    tal::Column& rows = body().children().add<tal::Column>(1);
    tal::Row& what = rows.children().add<tal::Row>(1);

    (void)what.children().add<tal::Label>(said::sending::sign_pack()).add_class("sign");

    tal::Label& named = what.children().add<tal::Label>(std::move(archive));

    named.add_class("title");
    named.elide = tal::Elide::middle;
    named.set_share(tal::Share{1, 12});

    tal::Label& much = what.children().add<tal::Label>(std::move(held));

    much.add_class("hint");
    much.set_share(tal::Share{0, 0, 1});

    // The names of the fields fill one column, as wide as the widest, so that what they name lines up.
    const int wide = std::max({tal::text::width(said::archive::encryption()), tal::text::width(said::archive::password_field()), tal::text::width(said::archive::repeat())}) + 1;
    const auto label = [wide](tal::Row& row, std::string said) {
        said.append(static_cast<std::size_t>(wide - tal::text::width(said)), ' ');
        (void)row.children().add<tal::Label>(std::move(said));
    };
    tal::Column& encrypting = rows.children().add<tal::Column>();
    tal::Row& choosing = encrypting.children().add<tal::Row>(1);
    std::vector<std::string> names;

    for (const tal::archive::Encryption one : ways_) names.push_back(way_named(one));

    label(choosing, said::archive::encryption());
    way_ = &choosing.children().add<Segments>(std::move(names));

    tal::Row& under = encrypting.children().add<tal::Row>(1);

    label(under, {});

    if (hides_names) {
        hide_ = std::make_shared<tal::Action>(said::archive::hide_names());
        hiding_ = &under.children().add<tal::Tick>(hide_, true);
    } else {
        way_note_ = &under.children().add<tal::Label>();
        way_note_->wrap = true;
        way_note_->set_share(tal::Share{1, 20});
    }

    tal::Row& first = rows.children().add<tal::Row>(1);

    label(first, said::archive::password_field());
    password_ = &first.children().add<tal::Field>();

    tal::Column& repeating = rows.children().add<tal::Column>();
    tal::Row& second = repeating.children().add<tal::Row>(1);

    label(second, said::archive::repeat());
    again_ = &second.children().add<tal::Field>();

    for (tal::Field* one : {password_, again_}) {
        one->set_share(tal::Share{1, tal::text::width(said::archive::names_visible())});
        one->hidden = true;
        heard_.add(one->on<tal::Changed>([this, one](tal::Changed& changed) {
            if (changed.of(one->text)) weigh();
        }));
    }

    tal::Row& saying = repeating.children().add<tal::Row>(1);

    label(saying, {});
    note_ = &saying.children().add<tal::Label>();
    note_->set_share(tal::Share{1, 20});

    go_ = std::make_shared<tal::Action>(said::archive::pack(), std::nullopt, tal::Key{tal::Code::enter});
    show_ = std::make_shared<tal::Action>(said::sources::show());
    cancel_ = std::make_shared<tal::Action>(said::forms::cancel());
    answer(go_);
    answer(show_);
    answer(cancel_);
    make_primary(*this, *go_);

    heard_.add(password_->on<tal::KeyEvent>([this](tal::KeyEvent& key) {
        if (key.key != tal::Key{tal::Code::enter} || password_->text->empty() || !again_->text->empty()) return;

        key.take();
        again_->focus();
    }));
    heard_.add(way_->on<tal::Changed>([this](tal::Changed& changed) {
        if (changed.of(way_->chosen)) say_way();
    }));
    heard_.add(go_->on<tal::Run>([this](tal::Run&) { give(); }));
    heard_.add(show_->on<tal::Run>([this](tal::Run&) {
        const bool shown = *password_->hidden;

        password_->hidden = !shown;
        again_->hidden = !shown;
        show_->set_text(shown ? said::sources::hide() : said::sources::show());
    }));
    heard_.add(cancel_->on<tal::Run>([this](tal::Run&) { close(); }));

    say_way();
    weigh();
}

// The focus goes to the password once the window is shown.
void LockForm::focus_first() { standing_ = standing(*this, *password_); }

// "Pack" on once both fields hold the same password, else off with the reason under the second
// field: no password yet, or not repeated to its end yet, or, once the second goes another way than
// the first, that they differ, the second field in the class "wrong".
void LockForm::weigh() {
    const std::string& password = *password_->text;
    const std::string& again = *again_->text;
    const bool unlike = !password.starts_with(again);
    const bool same = !password.empty() && password == again;

    go_->enable(same);
    note_->text = same ? std::string{} : unlike ? said::archive::unlike() : password.empty() ? said::archive::give_password() : said::archive::repeat_password();
    note_->set_classes(unlike ? std::vector<std::string>{"label", "warn"} : std::vector<std::string>{"label", "hint"});

    if (unlike) again_->add_class("wrong");
    else again_->drop_class("wrong");
}

// What is said under the ways to encrypt: the names stay readable, or that ZipCrypto is weaker.
void LockForm::say_way() {
    if (way_note_ == nullptr) return;

    const bool weaker = *way_->chosen < ways_.size() && ways_[*way_->chosen] == tal::archive::Encryption::zipcrypto;

    way_note_->text = weaker ? said::archive::weaker() : said::archive::names_visible();
    way_note_->set_classes(weaker ? std::vector<std::string>{"label", "warn"} : std::vector<std::string>{"label", "hint"});
}

// The fields emptied, the lock told (`LockGiven`) and the window closed; the copy told is wiped.
void LockForm::give() {
    if (password_->text->empty() || *password_->text != *again_->text) return;

    LockGiven given{tal::archive::Lock{*password_->text, *way_->chosen < ways_.size() ? ways_[*way_->chosen] : tal::archive::Encryption::aes256, hiding_ != nullptr && *hiding_->ticked}};

    password_->text = std::string{};
    again_->text = std::string{};
    notify(given);
    tal::crypto::wipe(given.lock.password);
    close();
}

}
