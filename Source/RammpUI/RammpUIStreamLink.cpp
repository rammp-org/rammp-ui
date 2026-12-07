// RammpUIStreamLink.cpp

#include "RammpUIStreamLink.h"

#include "Common/TcpSocketBuilder.h"
#include "Common/UdpSocketBuilder.h"
#include "Dom/JsonObject.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "HAL/Event.h"
#include "HAL/PlatformProcess.h"
#include "HAL/RunnableThread.h"
#include "Interfaces/IPv4/IPv4Address.h"
#include "Interfaces/IPv4/IPv4Endpoint.h"
#include "Misc/CoreDelegates.h"
#include "Misc/ScopeLock.h"
#include "RammpUIOffScreen.h"
#include "RammpUIStreamCapture.h"
#include "RammpUIStreamInput.h"
#include "RammpUIStreamProtocol.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Sockets.h"
#include "SocketSubsystem.h"
#include "Widgets/SWindow.h"

DEFINE_LOG_CATEGORY_STATIC(LogRammpUIStream, Log, All);

struct FRammpUIStreamLink::FConnection
{
	FSocket* Socket = nullptr;
	FString	 Peer;
	double	 LastHeardSeconds = 0.0; // receiver thread: when it last sent anything

	~FConnection()
	{
		if (Socket)
		{
			Socket->Close();
			ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->DestroySocket(Socket);
		}
	}
};

class FRammpUIStreamLink::FReceiver : public FRunnable
{
public:
	explicit FReceiver(FRammpUIStreamLink& InLink)
		: Link(InLink) {}
	virtual uint32 Run() override
	{
		Link.ReceiveLoop();
		return 0;
	}

private:
	FRammpUIStreamLink& Link;
};

class FRammpUIStreamLink::FSender : public FRunnable
{
public:
	explicit FSender(FRammpUIStreamLink& InLink)
		: Link(InLink) {}
	virtual uint32 Run() override
	{
		Link.SendLoop();
		return 0;
	}

private:
	FRammpUIStreamLink& Link;
};

namespace RammpUIStreamLink
{
	static void PutHeader(uint8* At, RammpUIStream::EMessage Type, uint32 Length)
	{
		const uint32 Words[3] = { RammpUIStream::Magic, static_cast<uint32>(Type), Length };
		FMemory::Memcpy(At, Words, sizeof(Words));
	}

	/** All of Data, or false (the streamer has gone). */
	static bool SendAll(FSocket& Socket, const uint8* Data, int64 Count)
	{
		while (Count > 0)
		{
			int32 Sent = 0;
			if (!Socket.Send(Data, static_cast<int32>(FMath::Min<int64>(Count, 1 << 30)), Sent) || Sent <= 0)
			{
				return false;
			}
			Data += Sent;
			Count -= Sent;
		}
		return true;
	}

	/** An INFO's JSON: the version, and whatever Fill adds. The one place INFO is written. */
	static FString MakeInfoJson(TFunctionRef<void(FJsonObject&)> Fill)
	{
		const TSharedRef<FJsonObject> Info = MakeShared<FJsonObject>();
		Info->SetNumberField(TEXT("version"), RammpUIStream::Version);
		Info->SetBoolField(TEXT("touch"), true); // takes "touch" messages (RammpUIStreamProtocol.h)
		Fill(*Info);
		FString							Json;
		const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Json);
		FJsonSerializer::Serialize(Info, Writer);
		return Json;
	}

	/** A message of another type than JSON is skipped up to this size (a newer streamer's); past it, the link is broken. */
	constexpr uint32 MaxOtherMessageBytes = 16 * 1024 * 1024;

	static bool SendMessage(FSocket& Socket, RammpUIStream::EMessage Type, const uint8* Payload, int64 Length)
	{
		uint8 Header[RammpUIStream::HeaderSize];
		PutHeader(Header, Type, static_cast<uint32>(Length));
		return SendAll(Socket, Header, sizeof(Header)) && SendAll(Socket, Payload, Length);
	}
} // namespace RammpUIStreamLink

using namespace RammpUIStreamLink;

TSharedPtr<FRammpUIStreamLink, ESPMode::ThreadSafe> FRammpUIStreamLink::Create(int32 Port)
{
	check(IsInGameThread());
	if (Port <= 0 || Port > 65535)
	{
		UE_LOG(LogRammpUIStream, Log, TEXT("UI stream link off (-RammpUIStreamPort=%d)"), Port);
		return nullptr;
	}
	TSharedPtr<FRammpUIStreamLink, ESPMode::ThreadSafe> Link = MakeShareable(new FRammpUIStreamLink(Port));
	if (!Link->Listen())
	{
		return nullptr;
	}

	TWeakPtr<FRammpUIStreamLink, ESPMode::ThreadSafe> Weak = Link;
	Link->Capture = MakeShared<FRammpUIStreamCapture, ESPMode::ThreadSafe>([Weak](const FRammpUIStreamCapture::FFrame& Frame, uint32 Epoch) {
		if (const TSharedPtr<FRammpUIStreamLink, ESPMode::ThreadSafe> Pinned = Weak.Pin())
		{
			Pinned->OnFrame(Frame, Epoch);
		}
	});
	Link->Capture->Register();
	Link->Input = MakeShared<FRammpUIStreamInput>();
	Link->SendWake = FPlatformProcess::GetSynchEventFromPool(false);
	Link->ReceiverRunnable = MakeUnique<FReceiver>(*Link);
	Link->SenderRunnable = MakeUnique<FSender>(*Link);
	Link->ReceiverThread = FRunnableThread::Create(Link->ReceiverRunnable.Get(), TEXT("RammpUIStreamReceive"));
	Link->SenderThread = FRunnableThread::Create(Link->SenderRunnable.Get(), TEXT("RammpUIStreamSend"));
	Link->TickHandle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateRaw(Link.Get(), &FRammpUIStreamLink::TickGame));
	// Not in the ticker, which runs after Slate has ticked and painted: a tap applied there is handled
	// a frame later than a real one, and one that arrives while the frame cap sleeps waits a frame more.
	Link->SamplingInputHandle = FCoreDelegates::OnSamplingInput.AddRaw(Link.Get(), &FRammpUIStreamLink::ApplyInput);
	return Link;
}

FRammpUIStreamLink::FRammpUIStreamLink(int32 InPort)
	: Port(InPort)
{
}

FRammpUIStreamLink::~FRammpUIStreamLink()
{
	check(!ReceiverThread && !SenderThread); // Shutdown first
	if (SendWake)
	{
		FPlatformProcess::ReturnSynchEventToPool(SendWake);
	}
}

bool FRammpUIStreamLink::Listen()
{
	// One RammpUI per port, decided atomically: a UDP socket bound to the same port number, without
	// reuse, is the token -- only one process can hold it, it goes with the process however that ends,
	// and UDP has no TIME_WAIT. The TCP listener itself is reusable, so a RammpUI restarted moments
	// after the last one binds through the old connections' TIME_WAIT; but on Linux and macOS UE's reuse
	// is SO_REUSEPORT as well, which on its own would let a second RammpUI bind the port and share the
	// streamer's connections with the first.
	Owner = FUdpSocketBuilder(TEXT("RammpUIStreamOwner")).BoundToEndpoint(FIPv4Endpoint(FIPv4Address(127, 0, 0, 1), Port)).Build();
	if (!Owner)
	{
		UE_LOG(LogRammpUIStream, Warning, TEXT("UI stream link: another RammpUI is already streaming on 127.0.0.1:%d; the UI streamer cannot capture this one (-RammpUIStreamPort=<another> to run both)"), Port);
		return false;
	}
	// Loopback only: the frames and the input are for the streamer on this machine, which serves
	// the network itself (with its own key and host checks).
	Listener = FTcpSocketBuilder(TEXT("RammpUIStreamListener"))
				   .AsReusable()
				   .AsBlocking()
				   .BoundToEndpoint(FIPv4Endpoint(FIPv4Address(127, 0, 0, 1), Port))
				   .Listening(1)
				   .Build();
	if (!Listener)
	{
		UE_LOG(LogRammpUIStream, Warning, TEXT("UI stream link: cannot listen on 127.0.0.1:%d (another program has it); the UI streamer cannot capture this one"), Port);
		CloseOwner();
		return false;
	}
	UE_LOG(LogRammpUIStream, Log, TEXT("UI stream link listening on 127.0.0.1:%d"), Port);
	return true;
}

void FRammpUIStreamLink::CloseOwner()
{
	if (Owner)
	{
		Owner->Close();
		ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->DestroySocket(Owner);
		Owner = nullptr;
	}
}

void FRammpUIStreamLink::Shutdown()
{
	check(IsInGameThread());
	bStopping = true;
	FTSTicker::GetCoreTicker().RemoveTicker(TickHandle);
	FCoreDelegates::OnSamplingInput.Remove(SamplingInputHandle);
	if (Capture)
	{
		Capture->Unregister();
	}
	if (Input)
	{
		Input->Shutdown();
	}
	{
		FScopeLock Lock(&Mutex);
		if (Current && Current->Socket)
		{
			Current->Socket->Shutdown(ESocketShutdownMode::ReadWrite); // unblocks a send in progress
		}
	}
	if (SendWake)
	{
		SendWake->Trigger();
	}
	for (FRunnableThread** Thread : { &ReceiverThread, &SenderThread })
	{
		if (*Thread)
		{
			(*Thread)->WaitForCompletion();
			delete *Thread;
			*Thread = nullptr;
		}
	}
	{
		FScopeLock Lock(&Mutex);
		Current.Reset();
		PendingFrame.Reset();
	}
	if (Listener)
	{
		Listener->Close();
		ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->DestroySocket(Listener);
		Listener = nullptr;
	}
	CloseOwner();
}

// ── game thread ──────────────────────────────────────────────

void FRammpUIStreamLink::ApplyInput()
{
	TSharedPtr<SWindow> GameWindow;
	if (GEngine && GEngine->GameViewport)
	{
		GameWindow = GEngine->GameViewport->GetWindow();
	}
	Input->Tick(GameWindow);
}

bool FRammpUIStreamLink::TickGame(float DeltaSeconds)
{
	TSharedPtr<SWindow> GameWindow;
	if (GEngine && GEngine->GameViewport)
	{
		GameWindow = GEngine->GameViewport->GetWindow();
	}
	Capture->SetTargetWindow(GameWindow.Get());

	// Off-screen with a size asked for (-ResX/-ResY), the window starts at the size UE limited it to and
	// is resized once it is up (FRammpUIModule). Until it has the size asked for -- or 5 s, if it
	// never gets there -- the streamer hears no size and gets no frames, so it never builds its stream
	// for the interim size and restarts it (every viewer reconnecting) when the real one comes.
	if (!bSizeSettled)
	{
		const FIntPoint Asked = RammpUIOffScreen::RequestedSize();
		const double	Now = FPlatformTime::Seconds();
		if (Asked == FIntPoint::ZeroValue)
		{
			bSizeSettled = true;
		}
		else
		{
			if (SizeWaitStartSeconds == 0.0)
			{
				SizeWaitStartSeconds = Now;
				Capture->RequireSize(Asked);
			}
			const FIntPoint Presented = Capture->GetBackBufferSize();
			if (Presented == Asked || Now - SizeWaitStartSeconds > 5.0)
			{
				if (Presented != Asked)
				{
					UE_LOG(LogRammpUIStream, Warning, TEXT("UI stream: the off-screen window is %dx%d, not the %dx%d asked for; streaming it as it is"), Presented.X, Presented.Y, Asked.X, Asked.Y);
				}
				bSizeSettled = true;
				Capture->RequireSize(FIntPoint::ZeroValue);
			}
			else
			{
				return true;
			}
		}
	}

	// The size the frames are: the game window's back buffer, as Slate last presented it (pixels,
	// which on a high-DPI display is not the viewport's size), else the viewport's until it has.
	FIntPoint Size = Capture->GetBackBufferSize();
	if (Size == FIntPoint::ZeroValue && GameWindow)
	{
		const FVector2D ViewportSize = GameWindow->GetViewportSize();
		Size = FIntPoint(FMath::RoundToInt(ViewportSize.X), FMath::RoundToInt(ViewportSize.Y));
	}
	const bool bCapturing = Capture->IsCapturing();
	if (bInfoDirty.exchange(false) || Size != InfoSize || bCapturing != bInfoCapturing)
	{
		if (bInfoCapturing && !bCapturing)
		{
			Capture->FreeWhenIdle();
		}
		InfoSize = Size;
		bInfoCapturing = bCapturing;
		QueueInfo(MakeInfoJson([&](FJsonObject& Info) {
			Info.SetNumberField(TEXT("width"), Size.X);
			Info.SetNumberField(TEXT("height"), Size.Y);
			Info.SetBoolField(TEXT("capturing"), bCapturing);
		}));
	}

	const double Now = FPlatformTime::Seconds();
	if (bCapturing && Now - LastStatsSeconds > 30.0)
	{
		if (LastStatsSeconds > 0.0)
		{
			const FRammpUIStreamCapture::FCounts Counts = Capture->GetCounts();
			UE_LOG(LogRammpUIStream, Log,
				TEXT("UI stream: %llu frames sent, %llu skipped for a newer one (%dx%d); of %llu presented, %llu captured, %llu not due, %llu with every readback in flight"),
				FramesSent.load(), FramesDropped.load(), Size.X, Size.Y, Counts.Presented, Counts.Captured, Counts.NotDue, Counts.AllInFlight);
		}
		LastStatsSeconds = Now;
	}
	return true;
}

// ── receiver thread ──────────────────────────────────────────

void FRammpUIStreamLink::ReceiveLoop()
{
	TArray<uint8>								 Buffer;
	TArray<uint8>								 Payload;
	uint8										 Chunk[64 * 1024];
	TSharedPtr<FConnection, ESPMode::ThreadSafe> Reading;
	while (!bStopping)
	{
		Accept();
		TSharedPtr<FConnection, ESPMode::ThreadSafe> Conn;
		{
			FScopeLock Lock(&Mutex);
			Conn = Current;
		}
		if (Conn != Reading)
		{
			Buffer.Reset(); // a new streamer: what the old one left half-sent is not its
			Reading = Conn;
			if (Conn)
			{
				Conn->LastHeardSeconds = FPlatformTime::Seconds();
			}
		}
		if (!Conn)
		{
			continue; // Accept waited
		}
		if (!Conn->Socket->Wait(ESocketWaitConditions::WaitForRead, FTimespan::FromMilliseconds(20)))
		{
			// A streamer pings every few seconds. One silent for longer has hung (or is not a streamer at
			// all), and holds the link that a working one would be refused: it goes.
			if (FPlatformTime::Seconds() - Conn->LastHeardSeconds > RammpUIStream::SilentStreamerSeconds)
			{
				Disconnect(*FString::Printf(TEXT("silent for %.0f s (a streamer pings every %.0f s)"), RammpUIStream::SilentStreamerSeconds, RammpUIStream::PingSeconds));
			}
			continue;
		}
		int32 Read = 0;
		if (!Conn->Socket->Recv(Chunk, sizeof(Chunk), Read) || Read <= 0)
		{
			Disconnect(TEXT("it closed the connection"));
			continue;
		}
		Conn->LastHeardSeconds = FPlatformTime::Seconds();
		Buffer.Append(Chunk, Read);

		int32 Used = 0;
		bool  bBroken = false;
		while (Buffer.Num() - Used >= RammpUIStream::HeaderSize)
		{
			uint32 Words[3];
			FMemory::Memcpy(Words, Buffer.GetData() + Used, sizeof(Words));
			const bool bJson = Words[1] == static_cast<uint32>(RammpUIStream::EMessage::Json);
			if (Words[0] != RammpUIStream::Magic || Words[2] > (bJson ? RammpUIStream::MaxJsonBytes : MaxOtherMessageBytes))
			{
				bBroken = true;
				break;
			}
			if (Buffer.Num() - Used < RammpUIStream::HeaderSize + static_cast<int32>(Words[2]))
			{
				break; // the rest is still on its way
			}
			Payload.Reset();
			Payload.Append(Buffer.GetData() + Used + RammpUIStream::HeaderSize, Words[2]);
			Used += RammpUIStream::HeaderSize + Words[2];
			if (!HandleMessage(Words[1], Payload))
			{
				bBroken = true;
				break;
			}
		}
		if (bBroken)
		{
			Disconnect(TEXT("it sent something that is not the RammpUI stream protocol"));
			continue;
		}
		Buffer.RemoveAt(0, Used, EAllowShrinking::No);
	}
}

void FRammpUIStreamLink::Accept()
{
	TSharedPtr<FConnection, ESPMode::ThreadSafe> Existing;
	{
		FScopeLock Lock(&Mutex);
		Existing = Current;
	}
	bool bPending = false;
	if (!Listener->WaitForPendingConnection(bPending, Existing ? FTimespan::Zero() : FTimespan::FromMilliseconds(100)) || !bPending)
	{
		return;
	}
	FSocket* Socket = Listener->Accept(TEXT("RammpUIStreamer"));
	if (!Socket)
	{
		return;
	}
	TSharedPtr<FConnection, ESPMode::ThreadSafe> Conn = MakeShared<FConnection, ESPMode::ThreadSafe>();
	Conn->Socket = Socket;
	TSharedRef<FInternetAddr> Peer = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->CreateInternetAddr();
	Socket->GetPeerAddress(*Peer);
	Conn->Peer = Peer->ToString(true);

	if (Existing)
	{
		// One streamer at a time, and the first keeps it: two that took the link from each other
		// would each reconnect and take it back, and both sets of viewers would stall every second. A
		// streamer that has gone has closed its connection (loopback: at once), so a restarted one
		// gets in. The newcomer is told why, and closed.
		const FString	   Json = MakeInfoJson([&](FJsonObject& Info) {
			 Info.SetStringField(TEXT("error"), FString::Printf(TEXT("RammpUI already has a UI streamer (from %s)"), *Existing->Peer));
		 });
		const FTCHARToUTF8 Utf8(*Json);
		SendMessage(*Socket, RammpUIStream::EMessage::Info, reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
		// Closed with what it sent unread, the connection would be reset, which can lose the INFO on the
		// way: read it away first (it is a streamer's few bytes, if anything), then end it.
		uint8  Discard[1024];
		uint32 Pending = 0;
		int32  Read = 0;
		for (int32 Guard = 0; Guard < 64 && Socket->HasPendingData(Pending) && Pending > 0; ++Guard)
		{
			Socket->Recv(Discard, sizeof(Discard), Read);
		}
		Socket->Shutdown(ESocketShutdownMode::Write);
		if (!bLoggedRefusal)
		{
			UE_LOG(LogRammpUIStream, Warning, TEXT("UI streamer from %s refused: %s is connected (logged once while it is)"), *Conn->Peer, *Existing->Peer);
			bLoggedRefusal = true;
		}
		return; // Conn closes the socket as it goes
	}

	Socket->SetNoDelay(true);
	int32 SendBufferSize = 0;
	Socket->SetSendBufferSize(16 * 1024 * 1024, SendBufferSize);
	// It starts the capture itself when someone watches; until then, it only needs the size -- which
	// goes first, before any frame, from what was last known (the game thread sends it again if it changes).
	Capture->Stop();
	Input->Release();
	{
		FScopeLock Lock(&Mutex);
		Current = Conn;
		PendingFrame.Reset();
		if (!LastInfo.IsEmpty())
		{
			PendingInfo = LastInfo;
		}
		else
		{
			// No size known yet -- the game thread has not ticked, or is busy loading the first map. The
			// streamer still hears from RammpUI at once (it waits for an INFO before it does anything,
			// pings included, and would be dropped as silent), and the game thread sends the real one.
			PendingInfo = MakeInfoJson([](FJsonObject& Info) {
				Info.SetNumberField(TEXT("width"), 0);
				Info.SetNumberField(TEXT("height"), 0);
				Info.SetBoolField(TEXT("capturing"), false);
			});
			bInfoDirty = true;
		}
	}
	bLoggedRefusal = false;
	SendWake->Trigger();
	UE_LOG(LogRammpUIStream, Log, TEXT("UI streamer connected from %s"), *Conn->Peer);
}

bool FRammpUIStreamLink::HandleMessage(uint32 Type, const TArray<uint8>& Payload)
{
	if (Type != static_cast<uint32>(RammpUIStream::EMessage::Json))
	{
		return true; // a newer streamer's message this RammpUI does not know: ignored
	}
	const FUTF8ToTCHAR				Text(reinterpret_cast<const ANSICHAR*>(Payload.GetData()), Payload.Num());
	TSharedPtr<FJsonObject>			Message;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(FString(Text.Length(), Text.Get()));
	if (!FJsonSerializer::Deserialize(Reader, Message) || !Message.IsValid())
	{
		return false;
	}
	FString Kind;
	Message->TryGetStringField(TEXT("type"), Kind);
	double X = 0.0, Y = 0.0;
	Message->TryGetNumberField(TEXT("x"), X);
	Message->TryGetNumberField(TEXT("y"), Y);
	if (Kind == TEXT("pointer"))
	{
		FString T;
		if (Message->TryGetStringField(TEXT("t"), T) && T.Len() == 1)
		{
			Input->Pointer(T[0], static_cast<float>(X), static_cast<float>(Y));
		}
	}
	else if (Kind == TEXT("touch"))
	{
		FString T;
		int32	Finger = -1;
		if (Message->TryGetStringField(TEXT("t"), T) && T.Len() == 1 && Message->TryGetNumberField(TEXT("f"), Finger))
		{
			Input->Touch(T[0], Finger, static_cast<float>(X), static_cast<float>(Y));
		}
	}
	else if (Kind == TEXT("wheel"))
	{
		int32 Steps = 0;
		Message->TryGetNumberField(TEXT("n"), Steps);
		Input->Wheel(Steps, static_cast<float>(X), static_cast<float>(Y));
	}
	else if (Kind == TEXT("release"))
	{
		Input->Release();
	}
	else if (Kind == TEXT("start") || Kind == TEXT("stop"))
	{
		// Under the lock the sender takes to decide to send a frame (SendLoop), so no frame of the capture
		// before is begun after this: one the sender took already is checked against the new epoch there,
		// one still waiting goes now, and one the render thread hands over from now on carries the old
		// epoch, and OnFrame drops it. (Start and Stop only change atomics: nothing waits under the lock.)
		FScopeLock Lock(&Mutex);
		if (Kind == TEXT("start"))
		{
			int32 Fps = 30;
			Message->TryGetNumberField(TEXT("fps"), Fps);
			Capture->Start(Fps);
		}
		else
		{
			Capture->Stop();
		}
		PendingFrame.Reset();
	}
	// "ping": nothing to do; it only says the streamer is alive (any message does).
	return true;
}

void FRammpUIStreamLink::Disconnect(const TCHAR* Why)
{
	TSharedPtr<FConnection, ESPMode::ThreadSafe> Old;
	{
		FScopeLock Lock(&Mutex);
		Old = MoveTemp(Current);
		PendingFrame.Reset();
	}
	if (Old)
	{
		Old->Socket->Shutdown(ESocketShutdownMode::ReadWrite);
		UE_LOG(LogRammpUIStream, Log, TEXT("UI streamer %s disconnected: %s"), *Old->Peer, Why);
	}
	Capture->Stop();
	Input->Release();
}

// ── sender thread ────────────────────────────────────────────

void FRammpUIStreamLink::SendLoop()
{
	TWeakPtr<FConnection, ESPMode::ThreadSafe> Failed; // the connection a send failed on, not retried (weak: it closes when dropped)
	while (!bStopping)
	{
		SendWake->Wait(FTimespan::FromMilliseconds(100));
		TSharedPtr<FConnection, ESPMode::ThreadSafe>   Conn;
		TSharedPtr<TArray<uint8>, ESPMode::ThreadSafe> Frame;
		uint32										   FrameEpoch = 0;
		TOptional<FString>							   Info;
		{
			FScopeLock Lock(&Mutex);
			Conn = Current;
			Frame = MoveTemp(PendingFrame);
			FrameEpoch = PendingFrameEpoch;
			Info = MoveTemp(PendingInfo);
			PendingFrame.Reset();
			PendingInfo.Reset();
		}
		if (!Conn || Conn == Failed.Pin())
		{
			continue;
		}
		bool bOk = true;
		if (Info)
		{
			const FTCHARToUTF8 Utf8(**Info);
			bOk = SendMessage(*Conn->Socket, RammpUIStream::EMessage::Info, reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
		}
		if (bOk && Frame)
		{
			// The decision to send it is taken under the lock a start or stop takes to change the capture
			// (HandleMessage): a frame of a capture since stopped or restarted -- one that came in while the
			// INFO above went out, say -- is dropped here, never begun.
			FScopeLock Lock(&Mutex);
			if (FrameEpoch != Capture->GetEpoch() || Conn != Current)
			{
				Frame.Reset();
			}
		}
		if (bOk && Frame)
		{
			bOk = SendMessage(*Conn->Socket, RammpUIStream::EMessage::Frame, Frame->GetData(), Frame->Num());
			if (bOk)
			{
				++FramesSent;
			}
		}
		if (!bOk)
		{
			// Part of a message may have gone: the streamer would wait for the rest for good. Shut the
			// connection down instead; the receiver sees it close and drops it, and the streamer reconnects.
			Failed = Conn;
			Conn->Socket->Shutdown(ESocketShutdownMode::ReadWrite);
		}
	}
}

// ── any thread ───────────────────────────────────────────────

void FRammpUIStreamLink::OnFrame(const TSharedRef<TArray<uint8>, ESPMode::ThreadSafe>& Payload, uint32 Epoch)
{
	{
		FScopeLock Lock(&Mutex);
		if (Epoch != Capture->GetEpoch())
		{
			return; // read back for a capture that has since stopped (or restarted): not this one's
		}
		if (!Current)
		{
			return;
		}
		if (PendingFrame)
		{
			++FramesDropped;
		}
		PendingFrame = Payload;
		PendingFrameEpoch = Epoch;
	}
	SendWake->Trigger();
}

void FRammpUIStreamLink::QueueInfo(const FString& Json)
{
	{
		FScopeLock Lock(&Mutex);
		PendingInfo = Json;
		LastInfo = Json;
	}
	SendWake->Trigger();
}
