// RammpUIStreamLink.h

#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "HAL/Runnable.h"
#include "Templates/SharedPointer.h"

#include <atomic>

class FEvent;
class FRammpUIStreamCapture;
class FRammpUIStreamInput;
class FRunnableThread;
class FSocket;
class SWindow;

/**
 * RammpUI's end of the link to the UI streamer (RammpUIStreamProtocol.h): listens on 127.0.0.1, hands
 * the streamer the captured frames and applies the pointer it sends back. Runs in a game (packaged or
 * -game), never in the editor, and costs nothing while no streamer asks for frames.
 *
 * Threads: one receives (and accepts a new streamer), one sends -- only the newest frame, so a slow
 * streamer costs frames, never memory or latency -- and the game thread follows the game window (its
 * ticker) and applies the input where the engine samples the platform's, so a tap is handled in the
 * frame it arrives before, as a real one is.
 */
class FRammpUIStreamLink : public TSharedFromThis<FRammpUIStreamLink, ESPMode::ThreadSafe>
{
public:
	/** Game thread. The link on Port (0: none), or null when it cannot listen there. */
	static TSharedPtr<FRammpUIStreamLink, ESPMode::ThreadSafe> Create(int32 Port);
	~FRammpUIStreamLink();

	/** Game thread: stops the threads, the capture and the input. */
	void Shutdown();

private:
	struct FConnection;
	class FReceiver;
	class FSender;

	explicit FRammpUIStreamLink(int32 InPort);
	bool Listen();
	void CloseOwner();
	bool TickGame(float DeltaSeconds);
	/** Game thread, as the engine samples input (before the game and Slate tick): the streamer's pointer. */
	void ApplyInput();

	// Receiver thread.
	void ReceiveLoop();
	void Accept();
	/** One message from the streamer, whole. False: it is broken, drop it. */
	bool HandleMessage(uint32 Type, const TArray<uint8>& Payload);
	void Disconnect(const TCHAR* Why);

	// Sender thread.
	void SendLoop();

	/** Render thread: a frame for the streamer (only the newest waits), read back for capture Epoch. */
	void OnFrame(const TSharedRef<TArray<uint8>, ESPMode::ThreadSafe>& Payload, uint32 Epoch);
	void QueueInfo(const FString& Json);

	const int32 Port;
	FSocket*	Listener = nullptr;
	FSocket*	Owner = nullptr; // a UDP socket on Port: held while this RammpUI owns the port

	TSharedPtr<FRammpUIStreamCapture, ESPMode::ThreadSafe> Capture;
	TSharedPtr<FRammpUIStreamInput>						   Input;

	FCriticalSection							   Mutex; // guards the next five, and orders a capture's start or stop with a frame's send
	TSharedPtr<FConnection, ESPMode::ThreadSafe>   Current;
	TSharedPtr<TArray<uint8>, ESPMode::ThreadSafe> PendingFrame;
	uint32										   PendingFrameEpoch = 0; // the capture PendingFrame was read back for
	TOptional<FString>							   PendingInfo;
	FString										   LastInfo;		   // sent first to each new streamer
	FEvent*										   SendWake = nullptr; // wakes the sender (an FEvent: needs no lock)

	std::atomic<bool>	bStopping{ false };
	std::atomic<bool>	bInfoDirty{ false };	// a new streamer: tell it the size even if unchanged
	bool				bLoggedRefusal = false; // receiver thread: a second streamer's refusal, logged once
	std::atomic<uint64> FramesSent{ 0 };
	std::atomic<uint64> FramesDropped{ 0 };

	TUniquePtr<FRunnable>	   ReceiverRunnable;
	TUniquePtr<FRunnable>	   SenderRunnable;
	FRunnableThread*		   ReceiverThread = nullptr;
	FRunnableThread*		   SenderThread = nullptr;
	FTSTicker::FDelegateHandle TickHandle;
	FDelegateHandle			   SamplingInputHandle;

	// Game thread only.
	TWeakPtr<SWindow> Window;
	FIntPoint		  InfoSize = FIntPoint::ZeroValue;
	bool			  bInfoCapturing = false;
	double			  LastStatsSeconds = 0.0;
	bool			  bSizeSettled = false;		  // the off-screen size asked for has taken (or was not asked for)
	double			  SizeWaitStartSeconds = 0.0; // when waiting for it began
};
