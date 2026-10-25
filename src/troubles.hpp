#pragma once

#include <exception>
#include <string>

#include "talcite/tls.hpp"
#include "twa/lang.hpp"

namespace twa::ui {

[[nodiscard]] std::string troubled(const std::exception& why, const Lang& said);

[[nodiscard]] std::string handshaken(talcite::net::TlsTrouble::Why why, const std::string& host, const Lang& said);

[[nodiscard]] std::string explained(const std::exception& why, const Lang& said);

}
