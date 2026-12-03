//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include "box.h"
#include "fwd.h"
#include "vector_overlay.h"

#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

// This is tev's IPC protocol: [uint32 length][uint8 type][payload], little-endian, with NUL-terminated strings,
// where the length includes its own four bytes. It is byte-compatible with tev, so tev's tevclient libraries work
// with HDRView unchanged. See https://github.com/Tom94/tev/blob/master/include/tev/Ipc.h
// Packets arrive from another process, so we check every count, offset and stride against the bytes present.

/// The operation a packet carries, numbered as in tev's protocol.
/**
    tev keeps the older versions for backward compatibility, and clients still send all of them.
*/
enum class IpcPacketType : uint8_t
{
    OpenImage      = 0,
    ReloadImage    = 1,
    CloseImage     = 2,
    UpdateImage    = 3,
    CreateImage    = 4,
    UpdateImageV2  = 5, ///< adds multiple channels per packet
    UpdateImageV3  = 6, ///< adds per-channel offset/stride into one shared payload
    OpenImageV2    = 7, ///< separates the image name from the channel selector
    VectorGraphics = 8, ///< overlay drawing commands; see vector_overlay.h
};

/// The largest packet we accept, since the sender chooses the length.
/**
    A whole 8K RGBA float frame in one packet is about 530 MB and valid, so the cap serves only to bound what a bad
    length field can allocate.
*/
inline constexpr uint32_t k_max_ipc_packet_size = 1u << 30; // 1 GiB

/// The most channels one packet may name, far more than any real image has but enough to bound the allocation.
inline constexpr int32_t k_max_ipc_channels = 4096;

struct IpcOpenImage
{
    std::string path;             ///< Path on the machine HDRView is running on
    std::string channel_selector; ///< Empty for OpenImage v1, which had no separate selector
    bool        grab_focus = false;
};

struct IpcReloadImage
{
    std::string name;
    bool        grab_focus = false;
};

struct IpcCloseImage
{
    std::string name;
};

struct IpcCreateImage
{
    std::string              name;
    bool                     grab_focus = false;
    int2                     size{0};
    std::vector<std::string> channel_names;
};

/// A rectangle of pixels for existing channels, sent as a renderer finishes them.
/**
    We keep the samples in the single interleaved block the sender wrote, and address them per channel as
    `data[offset[c] + px * stride[c]]` for `px` running row-major over `bounds`.
*/
struct IpcUpdateImage
{
    std::string              name;
    bool                     grab_focus = false;
    std::vector<std::string> channel_names;
    std::vector<int64_t>     channel_offsets; ///< index into `data` of each channel's first sample
    std::vector<int64_t>     channel_strides; ///< distance in samples between consecutive pixels
    Box2i                    bounds;          ///< half-open, in the image's pixel coordinates
    std::vector<float>       data;

    int num_channels() const { return int(channel_names.size()); }

    /// Distance in samples between consecutive rows of channel `c`; pairs with channel_strides[c].
    int64_t row_stride(int c) const { return int64_t(bounds.size().x) * channel_strides[c]; }
};

/// Drawing commands to draw over an image, in its pixel coordinates.
struct IpcVectorGraphics
{
    std::string            name;
    bool                   grab_focus = false;
    bool                   append     = false; ///< add to the existing overlay instead of replacing it
    std::vector<VgCommand> commands;
};

/// The most drawing commands one packet may carry, which bounds the allocation a bad count can cause.
inline constexpr int32_t k_max_ipc_vg_commands = 1 << 20;

/// A framed packet: the bytes as they travel, plus typed readers for the payload.
class IpcPacket
{
public:
    IpcPacket() = default;

    /**
        Take ownership of one framed packet, starting at its length prefix. This checks only the framing; the
        as_*() reader checks the payload.

        \throws std::runtime_error if the framing is not intact
    */
    IpcPacket(const char *data, size_t length);

    IpcPacketType type() const;

    const std::vector<char> &bytes() const { return m_bytes; }
    size_t                   size() const { return m_bytes.size(); }

    //@{ \name Payload readers. Each throws std::runtime_error if the packet is not that type, or if its
    /// contents do not describe the bytes present.
    IpcOpenImage      as_open_image() const;
    IpcReloadImage    as_reload_image() const;
    IpcCloseImage     as_close_image() const;
    IpcCreateImage    as_create_image() const;
    IpcUpdateImage    as_update_image() const;
    IpcVectorGraphics as_vector_graphics() const;
    //@}

private:
    std::vector<char> m_bytes;
};

/**
    Pull whole packets off a stream of received bytes.

    A recv() returns whatever has arrived, which may be part of a packet or several packets. We therefore accumulate
    bytes until a length prefix and the bytes it declares are both present, and keep any remainder for the next call.

    \param [in,out] buffer  Received bytes; whatever is left over on return is the start of the next packet
    \param on_packet        Invoked for each complete packet, in arrival order
    \throws std::runtime_error if the stream is unusable (a length no packet can have). The protocol has no
            framing marker to resynchronize to, so the caller should drop the connection.
*/
void extract_ipc_packets(std::vector<char> &buffer, const std::function<void(const IpcPacket &)> &on_packet);
