// RammpUIStreamCapture.h

#pragma once

#include "CoreMinimal.h"
#include "RHIFwd.h"
#include "Templates/SharedPointer.h"

#include <atomic>

class FEvent;
class FRHIGPUTextureReadback;
class FRunnable;
class FRunnableThread;
class ISlateViewportProvider;
class SWindow;

/**
 * Reads back the frames RammpUI's game window presents -- the 3D view and the UI over it, exactly
 * what the screen shows -- for the UI streamer (RammpUIStreamProtocol.h). The same with a window or
 * without one (-RenderOffScreen): it takes the window's back buffer from Slate, not the screen.
 *
 * Nothing is read back until Start, and nothing after Stop. While capturing, a frame is copied on
 * the GPU at most Fps times a second and read back asynchronously (a few frames in flight), so the
 * render thread never waits for the GPU; a frame whose readback is still in flight when the next is
 * due is skipped, not queued. A readback is handed on as soon as the GPU has finished it, not at the
 * next present (a frame later): while any is in flight, a thread of its own asks the render thread to
 * look every couple of milliseconds. A back buffer that is not BGRA8 (A2B10G10R10, the desktop default) is
 * converted on the GPU first.
 */
class FRammpUIStreamCapture : public TSharedFromThis<FRammpUIStreamCapture, ESPMode::ThreadSafe>
{
public:
	/** A FRAME message's payload: the frame header and the rows (RammpUIStreamProtocol.h). */
	using FFrame = TSharedRef<TArray<uint8>, ESPMode::ThreadSafe>;
	/** Called on the render thread with each frame read back, and the capture (epoch) it was read back for. */
	using FOnFrame = TFunction<void(const FFrame&, uint32 Epoch)>;

	explicit FRammpUIStreamCapture(FOnFrame InOnFrame);
	~FRammpUIStreamCapture();

	/** Game thread: hooks Slate's back buffer and starts the readback poller. Call once, after construction (it needs a shared ref). */
	void Register();
	/** Game thread: unhooks it and stops the poller. Frames still in flight are dropped. */
	void Unregister();

	/** Any thread: capture at most Fps frames a second (again with another Fps: change it). */
	void Start(int32 Fps);
	/** Any thread: stop capturing. */
	void Stop();
	/** Game thread: frees the capture's GPU and payload memory on the render thread, if it is not capturing. */
	void FreeWhenIdle();
	bool IsCapturing() const { return bCapturing.load(); }
	/** Any thread: the current capture; it changes at every Start and Stop. A frame of another is stale. */
	uint32 GetEpoch() const { return Epoch.load(); }

	/** Frames the window presented while capturing (since RammpUI started), and what became of them. For the log. */
	struct FCounts
	{
		uint64 Presented = 0;	// presented while capturing
		uint64 NotDue = 0;		// skipped: sooner than the fps asked for
		uint64 AllInFlight = 0; // skipped: every readback still waiting for the GPU
		uint64 Captured = 0;	// copied and read back
	};
	FCounts GetCounts() const { return { Presented.load(), NotDue.load(), AllInFlight.load(), Captured.load() }; }

	/** Any thread: capture only frames of this size (zero: any). For a window still on its way to the size asked for. */
	void RequireSize(FIntPoint Size) { RequiredSize = (static_cast<uint64>(FMath::Max(Size.X, 0)) << 32) | static_cast<uint32>(FMath::Max(Size.Y, 0)); }

	/** Any thread: the game window's back buffer size, as last presented (zero until it has been). */
	FIntPoint GetBackBufferSize() const
	{
		const uint64 Packed = BackBufferSize.load();
		return FIntPoint(static_cast<int32>(Packed >> 32), static_cast<int32>(Packed & 0xffffffff));
	}

	/** Game thread: the window to capture -- the game viewport's. Frames of any other window, and all
	 * frames while there is none (null), are ignored. */
	void SetTargetWindow(const SWindow* Window) { TargetWindow.store(Window); }

private:
	struct FSlot
	{
		TUniquePtr<FRHIGPUTextureReadback> Readback;
		FIntPoint						   Size = FIntPoint::ZeroValue;
		bool							   bInFlight = false;
		uint64							   Sequence = 0;
		uint64							   CaptureTimeUs = 0;
		uint32							   Epoch = 0; // the capture it was read back for
	};
	static constexpr int32 NumSlots = 3;

	/** Render thread, every frame Slate presents. */
	void OnBackBufferReady(SWindow& Window, ISlateViewportProvider& ViewportProvider);
	/** Render thread: hands on every readback that has landed. */
	void CollectReadbacks();
	/** Render thread: NumInFlight from the slots, and the poller woken when there are any. */
	void UpdateInFlight();
	/** Poller thread: while readbacks are in flight, has the render thread collect them every few ms. */
	void PollLoop();
	class FPoller;
	/** Render thread: drops every readback (stopped, or the size changed). */
	void ResetSlots();
	/** Render thread: frees the readbacks, the conversion texture and the payloads (nobody is watching). */
	void ReleaseResources();
	/** Render thread: a payload of Bytes, from the pool when one is free. */
	FFrame AcquirePayload(int32 Bytes);

	FOnFrame		  OnFrame;
	FDelegateHandle	  DelegateHandle;
	std::atomic<bool> bCapturing{ false };
	/** Microseconds between frames: 1e6 / fps. */
	std::atomic<int64>			MinIntervalUs{ 33333 };
	std::atomic<const SWindow*> TargetWindow{ nullptr };
	std::atomic<uint64>			BackBufferSize{ 0 }; // width << 32 | height
	std::atomic<uint64>			RequiredSize{ 0 };	 // width << 32 | height; 0: any
	/** Changes at every Start and Stop: readbacks begun in an earlier capture are not this one's. */
	std::atomic<uint32> Epoch{ 0 };
	std::atomic<uint64> Presented{ 0 };
	std::atomic<uint64> NotDue{ 0 };
	std::atomic<uint64> AllInFlight{ 0 };
	std::atomic<uint64> Captured{ 0 };

	// The poller: started by Register, stopped by Unregister.
	std::atomic<int32>	  NumInFlight{ 0 };			 // readbacks the GPU has yet to finish (render thread writes)
	std::atomic<bool>	  bCollectQueued{ false };	 // a collect is on its way to the render thread
	std::atomic<bool>	  bPolling{ false };		 // false: the poller stops, and a collect still on its way does nothing
	FEvent*				  PollWake = nullptr;		 // wakes the poller when a readback starts
	TUniquePtr<FRunnable> PollerRunnable;
	FRunnableThread*	  PollerThread = nullptr;

	// Render thread only.
	FSlot		   Slots[NumSlots];
	FTextureRHIRef Converted;	  // the BGRA8 copy of a back buffer of another format
	uint64		   NextDueUs = 0; // when the next frame is due (0: the next one is)
	uint32		   SeenEpoch = 0;
	/** Payloads handed out before, reused once nothing else holds them: no 8 MB allocation a frame. */
	TArray<FFrame, TInlineAllocator<4>> PayloadPool;
	uint64								NextSequence = 0;
	bool								bLoggedFormat = false;
};
