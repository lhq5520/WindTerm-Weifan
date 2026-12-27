#include "wt/transfer/Transfer.h"

#include "XYModem.h"
#include "ZModem.h"

namespace wt::transfer {

std::unique_ptr<Transfer> Transfer::create(const Options& options, Callbacks callbacks) {
    const bool sending = options.direction == Direction::Send;
    if (options.protocol == Protocol::ZModem) {
        if (sending) {
            return std::make_unique<ZModemSender>(options, std::move(callbacks));
        }
        return std::make_unique<ZModemReceiver>(options, std::move(callbacks));
    }
    if (sending) {
        return std::make_unique<XYModemSender>(options, std::move(callbacks));
    }
    return std::make_unique<XYModemReceiver>(options, std::move(callbacks));
}

ZModemDetector::Result ZModemDetector::feed(std::string_view data, std::size_t& offset) {
    // "**" ZDLE "B0" and the frame type: 0 (ZRQINIT, from sz) or 1 (ZRINIT, from rz).
    constexpr std::string_view kStart = "**\x18" "B0";
    for (std::size_t i = 0; i < data.size(); ++i) {
        if (m_matched == 0) {
            i = data.find('*', i);
            if (i == std::string_view::npos) {
                return Result::None;
            }
        }
        const char c = data[i];
        if (m_matched == kStart.size()) {
            const std::size_t matched = m_matched;
            m_matched = 0;
            if (c == '0' || c == '1') {
                offset = i >= matched ? i - matched : 0;
                return c == '0' ? Result::RemoteSends : Result::RemoteReceives;
            }
        } else if (c == kStart[m_matched]) {
            ++m_matched;
            continue;
        }
        if (c == '*') { // "***": still two of them
            m_matched = m_matched == 2 ? 2 : 1;
        } else {
            m_matched = 0;
        }
    }
    return Result::None;
}

} // namespace wt::transfer
