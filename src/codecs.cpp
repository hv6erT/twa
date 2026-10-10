#include "twa/codecs.hpp"

#include "json.hpp"

namespace twa::codecs {

// The one place where twa chooses who parses JSON. The seam rules forbid a process-wide registry on
// the library side (talcite imposes nothing on anyone), but the program is the user that decides,
// and it decides here, once. `Settings`, `Lang`, the skins (`twa::skins`) and `Handbook` have no
// constructor that `app/twa.cpp` could inject anything into (the first two are singletons), so they
// take the seam from here; `Store` gets a fake directly in the tests, because its constructor takes
// the seam.
//
// There is one provider per process, shared through a `shared_ptr`: the codec is stateless, so
// nothing stands in the way, and every caller gets its own `Seam` handle.
Json json() {
    static const std::shared_ptr<talcite::Codec<talcite::json::Value>> one = talcite::adapters::nlohmann::codec();

    return Json{one};
}

}
