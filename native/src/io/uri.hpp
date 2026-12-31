#pragma once

#include "core/text_encoding.hpp"

namespace frame::io {

// Data URIs decode into bytes. A filesystem URI decodes into a UTF-8 path
// before the caller applies the host's containment and device-name rules.
template<class Buffer>
bool decodeUriComponent(std::string_view uri, Buffer& out) {
    out.clear();
    out.reserve(uri.size());
    for (size_t i = 0; i < uri.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(uri[i]);
        if (c == '%') {
            if (uri.size() - i < 3) return false;
            const int hi = unicode::hexDigit(uri[i + 1]), lo = unicode::hexDigit(uri[i + 2]);
            if (hi < 0 || lo < 0) return false;
            c = static_cast<unsigned char>(hi * 16 + lo);
            i += 2;
        }
        out.push_back(static_cast<typename Buffer::value_type>(c));
    }
    return true;
}

} // namespace frame::io
