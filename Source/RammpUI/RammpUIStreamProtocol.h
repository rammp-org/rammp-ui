// RammpUIStreamProtocol.h

#pragma once

#include "CoreMinimal.h"

/**
 * The local link between RammpUI and its UI streamer (Scripts/UIStream/rammpui_stream.py): RammpUI
 * hands the streamer the frames it presents, and the streamer hands back a viewer's pointer. The
 * streamer encodes the frames and sends them to browsers over WebRTC; nothing here leaves the machine.
 *
 * TCP on 127.0.0.1, port 30040 (-RammpUIStreamPort=<port>; 0 turns the link off). One streamer at a
 * time: a new connection replaces the old one. Every message, both ways, is a 12-byte header and a
 * payload, little-endian:
 *
 *   magic "RUIS" (4 bytes) | type (uint32) | payload length (uint32) | payload
 *
 * RammpUI -> streamer
 *   1 INFO   JSON: {"version": 1, "width": W, "height": H, "capturing": bool}. Sent on connect and
 *            whenever the window's size or the capture state changes. W x H is the window's size in
 *            pixels; each FRAME carries the size it really is.
 *   2 FRAME  A 32-byte frame header -- width, height, stride (bytes a row), format (1 = BGRA8, B G R A
 *            in memory), all uint32; sequence, then capture time in microseconds (monotonic), both
 *            uint64 -- then height rows of stride bytes. Only while capturing, at most the asked fps;
 *            a frame the streamer is too slow to take is dropped, never queued.
 *
 * streamer -> RammpUI
 *  16 JSON   One object a message:
 *              {"type": "start", "fps": 30}       capture (again with another fps: change it)
 *              {"type": "stop"}                    stop capturing
 *              {"type": "pointer", "t": "d"|"m"|"u", "x": 0.5, "y": 0.5}
 *                                                  the left button down, a move, the button up, at x, y
 *                                                  in 0..1 of the window (as of the frames streamed)
 *              {"type": "wheel", "n": 3, "x": .., "y": ..}
 *                                                  n wheel clicks at x, y: positive scrolls down
 *              {"type": "release"}                 let go of a held button (the controller left)
 *            Unknown types are ignored, so either side can be newer.
 */
namespace RammpUIStream
{
	/** "RUIS" as the first four bytes of every message. */
	constexpr uint32 Magic = 0x53495552;
	constexpr uint32 Version = 1;
	constexpr int32	 HeaderSize = 12;
	constexpr int32	 FrameHeaderSize = 32;
	constexpr int32	 DefaultPort = 30040;
	/** The largest JSON message accepted from the streamer: anything bigger is a broken client. */
	constexpr uint32 MaxJsonBytes = 64 * 1024;

	enum class EMessage : uint32
	{
		Info = 1,
		Frame = 2,
		Json = 16,
	};

	enum class EFrameFormat : uint32
	{
		Bgra8 = 1,
	};
} // namespace RammpUIStream
