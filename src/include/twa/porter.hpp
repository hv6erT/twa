#pragma once

#include <chrono>
#include <cstdint>
#include <memory>

#include "talcite/promise.hpp"
#include "talcite/router.hpp"
#include "twa/codecs.hpp"

namespace twa::share {

class Porter {
public:
    virtual ~Porter() = default;

    Porter(const Porter&) = delete;
    Porter& operator=(const Porter&) = delete;
    Porter(Porter&&) = delete;
    Porter& operator=(Porter&&) = delete;

    [[nodiscard]] virtual talcite::Promise<talcite::net::Opening> opened(std::uint16_t inside,
                                                                         std::chrono::seconds lasting) = 0;

    [[nodiscard]] virtual talcite::Promise<void> closed(talcite::net::Opening one) = 0;

protected:
    Porter() = default;
};

[[nodiscard]] std::shared_ptr<Porter> routed(codecs::Xml xml);

}
