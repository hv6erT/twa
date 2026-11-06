#pragma once

#include <memory>
#include <utility>

#include "talcite/json.hpp"
#include "talcite/meta.hpp"
#include "talcite/seam.hpp"
#include "talcite/unpack.hpp"
#include "talcite/xml.hpp"

namespace twa::shelf {

struct Recall;

class Listings;

}

namespace twa::codecs {

using Xml = talcite::Seam<talcite::Codec<talcite::xml::Document>>;

using Json = talcite::Seam<talcite::Codec<talcite::json::Value>>;

using Meta = talcite::Seam<talcite::MetaProvider>;

using Unpack = talcite::Seam<talcite::UnpackProvider>;

struct Readers {
    Readers(Xml given = {}, Meta seen = {}, Unpack packed = {}) : xml(std::move(given)), meta(std::move(seen)), unpacking(std::move(packed)) {}

    Xml xml;
    Meta meta;
    Unpack unpacking;
    std::shared_ptr<const shelf::Recall> recall{};
    std::shared_ptr<shelf::Listings> listings{};
};

[[nodiscard]] Json json();

}
