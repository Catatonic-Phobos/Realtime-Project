#pragma once
// Parser for the RTP-MIDI MIDI command section (RFC 6295, section 3).
// Pure C++ (no Windows headers) so it can be unit tested on its own.

#include <cstddef>
#include <cstdint>
#include <vector>

namespace rtpmidi {

constexpr size_t kRtpHeaderBytes = 12;
constexpr size_t kMaxSysExBytes = 64 * 1024;

// Reassembly state for SysEx messages split across packets (one per peer).
struct SysExState {
    std::vector<uint8_t> data;
    bool open = false;
};

namespace detail {

inline int DataLength(uint8_t status) {
    if (status < 0xF0) {
        const uint8_t kind = status & 0xF0;
        return (kind == 0xC0 || kind == 0xD0) ? 1 : 2;
    }
    if (status == 0xF1 || status == 0xF3) return 1;
    if (status == 0xF2) return 2;
    return 0;
}

} // namespace detail

// Parses one RTP-MIDI packet and calls emit(const uint8_t* bytes, size_t len)
// once per complete MIDI message (short message or whole SysEx). The recovery
// journal that may follow the command section is ignored.
// Returns false when the packet is not a well formed RTP packet.
template <class Emit>
bool ParsePacket(const uint8_t* pkt, size_t size, SysExState& sx, Emit&& emit) {
    if (size <= kRtpHeaderBytes || (pkt[0] & 0xC0) != 0x80) return false;

    size_t pos = kRtpHeaderBytes;
    const uint8_t flags = pkt[pos++];
    size_t listLen = flags & 0x0F;
    if (flags & 0x80) {   // B: 12-bit length
        if (pos >= size) return false;
        listLen = (listLen << 8) | pkt[pos++];
    }
    if (listLen > size - pos) return false;

    const size_t end = pos + listLen;
    bool needDelta = (flags & 0x20) != 0;   // Z: first command has a delta time
    uint8_t running = 0;

    while (pos < end) {
        if (needDelta) {
            // 1 to 4 octets, high bit = more to come
            for (int n = 0; n < 4 && pos < end; ++n)
                if (!(pkt[pos++] & 0x80)) break;
            if (pos >= end) break;
        }
        needDelta = true;

        const uint8_t first = pkt[pos];

        // SysEx, complete or segmented:
        //   F0..F7 whole, F0..F0 first, F7..F0 middle, F7..F7 last, F7..F4 cancel
        if (first == 0xF0 || first == 0xF7) {
            ++pos;
            running = 0;
            if (first == 0xF0) {
                sx.data.assign(1, 0xF0);
                sx.open = true;
            }
            bool terminated = false;
            while (pos < end && !terminated) {
                const uint8_t b = pkt[pos++];
                if (b == 0xF7) {
                    if (sx.open) {
                        sx.data.push_back(0xF7);
                        emit(sx.data.data(), sx.data.size());
                    }
                    sx.open = false;
                    terminated = true;
                } else if (b == 0xF0) {
                    terminated = true;          // continues in a later segment
                } else if (b == 0xF4) {
                    sx.open = false;            // cancelled by the sender
                    terminated = true;
                } else if (b >= 0xF8) {
                    emit(&b, 1);                // real-time inside SysEx
                } else if (sx.open) {
                    if (sx.data.size() >= kMaxSysExBytes) sx.open = false;
                    else sx.data.push_back(b);
                }
            }
            if (!sx.open) sx.data.clear();
            continue;
        }

        if (first >= 0xF8) {                    // real-time: keeps running status
            emit(&first, 1);
            ++pos;
            continue;
        }

        uint8_t msg[3] = {};
        if (first & 0x80) {
            msg[0] = first;
            ++pos;
            running = (first < 0xF0) ? first : 0;
        } else if (running) {
            msg[0] = running;
        } else {
            return true;                        // data without status: drop rest
        }

        const int need = detail::DataLength(msg[0]);
        if (pos + need > end) break;            // truncated command
        for (int k = 0; k < need; ++k) msg[1 + k] = pkt[pos++];
        if (msg[0] != 0xF4 && msg[0] != 0xF5) emit(msg, (size_t)(1 + need));
    }
    return true;
}

} // namespace rtpmidi
