#pragma once

#include <cstddef>
#include <memory>
#include <string>

#include "talcite/button.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/form.hpp"
#include "talcite/modal.hpp"
#include "talcite/modals.hpp"
#include "talcite/tick.hpp"
#include "twa/hooked.hpp"
#include "twa/lang.hpp"

namespace twa::ui {

void spare(talcite::ui::Modal& one);

[[nodiscard]] talcite::ui::Hook escapable(talcite::ui::Modal& one);

[[nodiscard]] talcite::ui::Hook helpful(talcite::ui::Modal& one, std::string section);

[[nodiscard]] talcite::ui::Modals* layered(talcite::ui::Node& one);

template <typename Window>
std::shared_ptr<talcite::ui::Button> buttoned_as(Window& one, const char* section, const char* key) {
    const Lang& said = Lang::instance();

    const std::shared_ptr<talcite::ui::Button> made = one.buttons().add(said.get(section, key, "text"));

    std::size_t at = 0;

    const std::string& letter = said.get(section, key, "key");

    if (!letter.empty()) made->keys().add(talcite::ui::Key{talcite::utf8::decode(letter, at)});

    return made;
}

struct Boxed {
    std::shared_ptr<Hooked<talcite::ui::Form>> form;
    std::shared_ptr<talcite::ui::Button> ok;
    std::shared_ptr<talcite::ui::Button> cancel;
};

struct Okayed {
    std::shared_ptr<talcite::ui::Button> ok;
    std::shared_ptr<talcite::ui::Button> cancel;
    Hooks heard;
};

[[nodiscard]] Okayed okayed(talcite::ui::Form& form, const Lang& said);

[[nodiscard]] Boxed boxed(const Lang& said, const std::string& title);

[[nodiscard]] std::shared_ptr<talcite::ui::Tick> ticked(const Lang& said, const char* section, const char* key,
                                                        bool on);

}
