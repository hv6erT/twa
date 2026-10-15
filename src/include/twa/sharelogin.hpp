#pragma once

#include <memory>
#include <optional>
#include <string>

#include "talcite/field.hpp"
#include "talcite/form.hpp"
#include "talcite/tick.hpp"
#include "twa/hooked.hpp"

namespace twa::ui {

struct Login {
    std::string user;
    std::string password;
    bool remember = false;
};

class ShareLogin : public Hooked<talcite::ui::Form> {
public:
    ShareLogin(const std::string& address, const std::string& user, bool rememberable, const std::string& trouble);

    ~ShareLogin() override;

    [[nodiscard]] std::optional<Login> taken();

private:
    std::shared_ptr<talcite::ui::Field> user_;
    std::shared_ptr<talcite::ui::Field> password_;
    std::shared_ptr<talcite::ui::Tick> remember_;
    std::optional<Login> login_;
};

}
