// RammpUIStreamCapture.cpp

#include "RammpUIStreamCapture.h"

#include "CommonRenderResources.h"
#include "Framework/Application/SlateApplication.h"
#include "Async/TaskGraphInterfaces.h"
#include "GlobalShader.h"
#include "HAL/Event.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "HAL/Runnable.h"
#include "HAL/RunnableThread.h"
#include "Modules/ModuleManager.h"
#include "PipelineStateCache.h"
#include "RHICommandList.h"
#include "RHIGPUReadback.h"
#include "RHIStaticStates.h"
#include "RammpUIStreamProtocol.h"
#include "RendererInterface.h"
#include "RenderingThread.h"
#include "Rendering/SlateRenderer.h"
#include "ScreenRendering.h"
#include "Slate/SlateViewportProvider.h"

DEFINE_LOG_CATEGORY_STATIC(LogRammpUIStreamCapture, Log, All);

namespace RammpUIStreamCapture
{
	static uint64 NowUs()
	{
		return static_cast<uint64>(FPlatformTime::Seconds() * 1e6);
	}

	static void PutU32(uint8* At, uint32 Value)
	{
		FMemory::Memcpy(At, &Value, sizeof(Value)); // every platform RammpUI ships on is little-endian
	}

	static void PutU64(uint8* At, uint64 Value)
	{
		FMemory::Memcpy(At, &Value, sizeof(Value));
	}

	/**
	 * Source drawn into Dest (BGRA8, the same size) on the GPU: the back buffer's format converted, as
	 * PixelCapture does for Pixel Streaming. Leaves Source readable as a shader resource and Dest as a
	 * copy source.
	 */
	static void DrawConverted(FRHICommandListImmediate& RHICmdList, FRHITexture* Source, FRHITexture* Dest)
	{
		const FIntPoint Size(Dest->GetDesc().Extent);
		RHICmdList.Transition(FRHITransitionInfo(Source, ERHIAccess::Unknown, ERHIAccess::SRVGraphics));
		RHICmdList.Transition(FRHITransitionInfo(Dest, ERHIAccess::Unknown, ERHIAccess::RTV));

		FRHIRenderPassInfo RPInfo(Dest, ERenderTargetActions::DontLoad_Store);
		RHICmdList.BeginRenderPass(RPInfo, TEXT("RammpUIStreamCapture"));
		{
			FGlobalShaderMap*		 VSPSMap = GetGlobalShaderMap(GMaxRHIFeatureLevel);
			TShaderMapRef<FScreenVS> VertexShader(VSPSMap);
			TShaderMapRef<FScreenPS> PixelShader(VSPSMap);

			RHICmdList.SetViewport(0, 0, 0.0f, Size.X, Size.Y, 1.0f);

			FGraphicsPipelineStateInitializer GraphicsPSOInit;
			RHICmdList.ApplyCachedRenderTargets(GraphicsPSOInit);
			GraphicsPSOInit.BlendState = TStaticBlendState<>::GetRHI();
			GraphicsPSOInit.RasterizerState = TStaticRasterizerState<>::GetRHI();
			GraphicsPSOInit.DepthStencilState = TStaticDepthStencilState<false, CF_Always>::GetRHI();
			GraphicsPSOInit.BoundShaderState.VertexDeclarationRHI = GFilterVertexDeclaration.VertexDeclarationRHI;
			GraphicsPSOInit.BoundShaderState.VertexShaderRHI = VertexShader.GetVertexShader();
			GraphicsPSOInit.BoundShaderState.PixelShaderRHI = PixelShader.GetPixelShader();
			GraphicsPSOInit.PrimitiveType = PT_TriangleList;
			SetGraphicsPipelineState(RHICmdList, GraphicsPSOInit, 0);
			SetShaderParametersLegacyPS(RHICmdList, PixelShader, TStaticSamplerState<SF_Point>::GetRHI(), Source);

			IRendererModule& Renderer = FModuleManager::GetModuleChecked<IRendererModule>(TEXT("Renderer"));
			Renderer.DrawRectangle(RHICmdList, 0, 0, Size.X, Size.Y, 0, 0, 1, 1, Size, FIntPoint(1, 1), VertexShader, EDRF_Default);
		}
		RHICmdList.EndRenderPass();
		RHICmdList.Transition(FRHITransitionInfo(Dest, ERHIAccess::RTV, ERHIAccess::CopySrc));
	}
} // namespace RammpUIStreamCapture

using namespace RammpUIStreamCapture;

class FRammpUIStreamCapture::FPoller : public FRunnable
{
public:
	explicit FPoller(FRammpUIStreamCapture& InCapture)
		: Capture(InCapture) {}
	virtual uint32 Run() override
	{
		Capture.PollLoop();
		return 0;
	}

private:
	FRammpUIStreamCapture& Capture;
};

FRammpUIStreamCapture::FRammpUIStreamCapture(FOnFrame InOnFrame)
	: OnFrame(MoveTemp(InOnFrame))
{
}

FRammpUIStreamCapture::~FRammpUIStreamCapture()
{
	// The render thread owns the readbacks and the conversion texture: they go with this object, which
	// the render thread no longer reaches once the delegate is removed (Unregister, then a flush).
	check(!PollerThread); // Unregister first
	if (PollWake)
	{
		FPlatformProcess::ReturnSynchEventToPool(PollWake);
	}
}

void FRammpUIStreamCapture::Register()
{
	check(IsInGameThread());
	if (!DelegateHandle.IsValid() && FSlateApplication::IsInitialized() && FSlateApplication::Get().GetRenderer())
	{
		DelegateHandle = FSlateApplication::Get().GetRenderer()->OnBackBufferReadyToPresent().AddSP(this, &FRammpUIStreamCapture::OnBackBufferReady);
	}
	if (!PollerThread && FPlatformProcess::SupportsMultithreading())
	{
		if (!PollWake)
		{
			PollWake = FPlatformProcess::GetSynchEventFromPool(false);
		}
		bPolling = true;
		PollerRunnable = MakeUnique<FPoller>(*this);
		PollerThread = FRunnableThread::Create(PollerRunnable.Get(), TEXT("RammpUIStreamReadback"), 0, TPri_AboveNormal);
	}
}

void FRammpUIStreamCapture::Unregister()
{
	check(IsInGameThread());
	bCapturing = false;
	if (DelegateHandle.IsValid() && FSlateApplication::IsInitialized() && FSlateApplication::Get().GetRenderer())
	{
		FSlateApplication::Get().GetRenderer()->OnBackBufferReadyToPresent().Remove(DelegateHandle);
	}
	DelegateHandle.Reset();
	bPolling = false; // a collect still on its way to the render thread does nothing
	if (PollerThread)
	{
		PollWake->Trigger();
		PollerThread->WaitForCompletion();
		delete PollerThread;
		PollerThread = nullptr;
		PollerRunnable.Reset();
	}
	FlushRenderingCommands(); // no OnBackBufferReady still running on the render thread after this
}

void FRammpUIStreamCapture::PollLoop()
{
	// The render thread looks at the readbacks only when Slate presents -- a frame (33 ms at 30 fps)
	// after the copy was queued, though the GPU finishes it within the frame it was drawn in. So while
	// any is in flight, this asks the render thread to collect every 2 ms: a task on the render thread,
	// at most one at a time. Checking a readback there is cheap and never waits (Lock only maps a
	// staging texture whose fence has passed).
	const TWeakPtr<FRammpUIStreamCapture, ESPMode::ThreadSafe> Weak = AsWeak();
	while (bPolling.load())
	{
		if (NumInFlight.load() == 0)
		{
			PollWake->Wait(FTimespan::FromMilliseconds(100));
			continue;
		}
		if (!bCollectQueued.exchange(true))
		{
			FFunctionGraphTask::CreateAndDispatchWhenReady([Weak]() {
				if (const TSharedPtr<FRammpUIStreamCapture, ESPMode::ThreadSafe> This = Weak.Pin())
				{
					This->bCollectQueued = false;
					if (This->bPolling.load() && This->bCapturing.load())
					{
						This->CollectReadbacks();
					}
				}
			},
				TStatId(), nullptr, ENamedThreads::GetRenderThread());
		}
		FPlatformProcess::SleepNoStats(0.002f);
	}
}

void FRammpUIStreamCapture::UpdateInFlight()
{
	int32 Count = 0;
	for (const FSlot& Slot : Slots)
	{
		Count += Slot.bInFlight ? 1 : 0;
	}
	NumInFlight = Count;
	if (Count > 0 && PollWake)
	{
		PollWake->Trigger();
	}
}

void FRammpUIStreamCapture::Start(int32 Fps)
{
	const int32 Clamped = FMath::Clamp(Fps, 1, 120);
	MinIntervalUs = static_cast<int64>(1e6 / Clamped);
	// Every start is a new capture, already capturing or not (a streamer that rebuilt its stream starts
	// again): readbacks begun before it are not its, and its schedule starts afresh.
	++Epoch;
	if (!bCapturing.exchange(true))
	{
		UE_LOG(LogRammpUIStreamCapture, Log, TEXT("capturing the game window, at most %d fps"), Clamped);
	}
}

void FRammpUIStreamCapture::FreeWhenIdle()
{
	check(IsInGameThread());
	// Normally freed by the next present of the game window with capture off; this covers a window that
	// went (or changed) while capturing, which no present of the target would reach.
	ENQUEUE_RENDER_COMMAND(RammpUIStreamFreeWhenIdle)
	([This = AsShared()](FRHICommandListImmediate&) {
		if (!This->bCapturing.load())
		{
			This->ReleaseResources();
		}
	});
}

void FRammpUIStreamCapture::Stop()
{
	if (bCapturing.exchange(false))
	{
		++Epoch;
		UE_LOG(LogRammpUIStreamCapture, Log, TEXT("capture stopped"));
	}
}

void FRammpUIStreamCapture::OnBackBufferReady(SWindow& Window, ISlateViewportProvider& ViewportProvider)
{
	check(IsInRenderingThread());
	if (TargetWindow.load() != &Window)
	{
		return; // another window (a dialog), or no game window yet: not what the streamer shows
	}
	if (FRHITexture* PresentedBuffer = ViewportProvider.GetBackBufferResource())
	{
		const FIntPoint Extent(PresentedBuffer->GetDesc().Extent);
		BackBufferSize = (static_cast<uint64>(FMath::Max(Extent.X, 0)) << 32) | static_cast<uint32>(FMath::Max(Extent.Y, 0));
	}
	if (const uint64 Required = RequiredSize.load(); Required != 0 && Required != BackBufferSize.load())
	{
		return; // not yet the size asked for (an off-screen window being resized): nothing for the streamer
	}
	if (!bCapturing.load())
	{
		ReleaseResources(); // ~30 MB of readbacks, conversion and payloads at 1080x1920: not kept for nobody
		return;
	}
	if (const uint32 CurrentEpoch = Epoch.load(); CurrentEpoch != SeenEpoch)
	{
		ResetSlots(); // a new capture: readbacks still in flight are the last one's, and so is the schedule
		SeenEpoch = CurrentEpoch;
	}

	CollectReadbacks();
	++Presented;

	// At most fps frames a second, on a schedule rather than a minimum gap: a frame that comes up to a
	// quarter of a period early still counts, so a window drawn at 30 fps and streamed at 30 keeps
	// every frame through its jitter (a minimum gap of a period skipped every early one, ~18 of 30),
	// and one drawn at 60 keeps every second frame.
	const uint64 Now = NowUs();
	const uint64 Interval = static_cast<uint64>(FMath::Max<int64>(MinIntervalUs.load(), 1));
	if (NextDueUs != 0 && Now + Interval / 4 < NextDueUs)
	{
		++NotDue;
		return;
	}

	FRHITexture* BackBuffer = ViewportProvider.GetBackBufferResource();
	if (!BackBuffer)
	{
		return;
	}
	const FIntPoint Size(BackBuffer->GetDesc().Extent);
	if (Size.X <= 0 || Size.Y <= 0)
	{
		return;
	}

	FSlot* Free = nullptr;
	for (FSlot& Slot : Slots)
	{
		if (Slot.bInFlight && Slot.Size != Size)
		{
			Slot.bInFlight = false; // read back at another size: no longer what is shown
			Slot.Readback.Reset();
		}
		if (!Slot.bInFlight && !Free)
		{
			Free = &Slot;
		}
	}
	if (!Free)
	{
		++AllInFlight;
		return; // every readback still in flight: the GPU or the streamer is behind, skip this frame
	}

	FRHICommandListImmediate& RHICmdList = FRHICommandListImmediate::Get();
	const EPixelFormat		  Format = BackBuffer->GetDesc().Format;
	FRHITexture*			  Source = BackBuffer;
	if (Format != PF_B8G8R8A8)
	{
		if (!bLoggedFormat)
		{
			UE_LOG(LogRammpUIStreamCapture, Log, TEXT("back buffer is %s: converted to BGRA8 on the GPU"), GetPixelFormatString(Format));
			bLoggedFormat = true;
		}
		if (!Converted || FIntPoint(Converted->GetDesc().Extent) != Size)
		{
			const FRHITextureCreateDesc Desc = FRHITextureCreateDesc::Create2D(TEXT("RammpUIStreamCapture.Converted"), Size.X, Size.Y, PF_B8G8R8A8)
												   .SetFlags(ETextureCreateFlags::RenderTargetable)
												   .SetInitialState(ERHIAccess::CopySrc)
												   .SetClearValue(FClearValueBinding::None);
			Converted = RHICmdList.CreateTexture(Desc);
		}
		DrawConverted(RHICmdList, BackBuffer, Converted);
		Source = Converted;
	}
	else
	{
		RHICmdList.Transition(FRHITransitionInfo(BackBuffer, ERHIAccess::Unknown, ERHIAccess::CopySrc));
	}

	if (!Free->Readback || Free->Size != Size)
	{
		// A readback keeps the staging texture of its first copy: one per size.
		Free->Readback = MakeUnique<FRHIGPUTextureReadback>(TEXT("RammpUIStreamCapture"));
	}
	Free->Readback->EnqueueCopy(RHICmdList, Source);
	Free->Size = Size;
	Free->bInFlight = true;
	Free->Sequence = NextSequence++;
	Free->Epoch = SeenEpoch;
	Free->CaptureTimeUs = Now;
	++Captured;
	UpdateInFlight();
	// The next frame is due a period after this one was -- or, after a stall, a period from now.
	NextDueUs = (NextDueUs == 0 || Now > NextDueUs + Interval) ? Now + Interval : NextDueUs + Interval;

	// Back to where Slate left it, ready to present.
	RHICmdList.Transition(FRHITransitionInfo(BackBuffer, ERHIAccess::Unknown, ERHIAccess::Present));
}

void FRammpUIStreamCapture::CollectReadbacks()
{
	// Oldest first, so frames go out in order.
	TArray<FSlot*, TInlineAllocator<NumSlots>> Ready;
	for (FSlot& Slot : Slots)
	{
		if (Slot.bInFlight && Slot.Readback && Slot.Readback->IsReady())
		{
			Ready.Add(&Slot);
		}
	}
	Ready.Sort([](const FSlot& A, const FSlot& B) { return A.Sequence < B.Sequence; });

	for (FSlot* Slot : Ready)
	{
		Slot->bInFlight = false;
		int32		 RowPitchInPixels = 0;
		int32		 BufferHeight = 0;
		const uint8* Src = static_cast<const uint8*>(Slot->Readback->Lock(RowPitchInPixels, &BufferHeight));
		if (!Src || RowPitchInPixels < Slot->Size.X)
		{
			if (Src)
			{
				Slot->Readback->Unlock();
			}
			continue;
		}
		const uint32 Width = Slot->Size.X;
		const uint32 Height = Slot->Size.Y;
		const uint32 Stride = Width * 4;

		FFrame Payload = AcquirePayload(RammpUIStream::FrameHeaderSize + Stride * Height);
		uint8* Out = Payload->GetData();
		PutU32(Out + 0, Width);
		PutU32(Out + 4, Height);
		PutU32(Out + 8, Stride);
		PutU32(Out + 12, static_cast<uint32>(RammpUIStream::EFrameFormat::Bgra8));
		PutU64(Out + 16, Slot->Sequence);
		PutU64(Out + 24, Slot->CaptureTimeUs);
		uint8*		 Rows = Out + RammpUIStream::FrameHeaderSize;
		const SIZE_T SrcPitch = static_cast<SIZE_T>(RowPitchInPixels) * 4;
		if (SrcPitch == Stride)
		{
			FMemory::Memcpy(Rows, Src, static_cast<SIZE_T>(Stride) * Height);
		}
		else
		{
			for (uint32 Y = 0; Y < Height; ++Y)
			{
				FMemory::Memcpy(Rows + static_cast<SIZE_T>(Y) * Stride, Src + Y * SrcPitch, Stride);
			}
		}
		Slot->Readback->Unlock();
		OnFrame(Payload, Slot->Epoch);
	}
	UpdateInFlight();
}

FRammpUIStreamCapture::FFrame FRammpUIStreamCapture::AcquirePayload(int32 Bytes)
{
	// One the pool alone holds -- the link has sent it, or dropped it for a newer one -- is free.
	for (const FFrame& Pooled : PayloadPool)
	{
		if (Pooled.GetSharedReferenceCount() == 1 && Pooled->Num() == Bytes)
		{
			return Pooled;
		}
	}
	FFrame Fresh = MakeShared<TArray<uint8>, ESPMode::ThreadSafe>();
	Fresh->SetNumUninitialized(Bytes);
	// Kept for next time in place of one that is free (of another size) or, the pool full and none
	// free, not kept at all.
	if (PayloadPool.Num() < 4)
	{
		PayloadPool.Add(Fresh);
	}
	else
	{
		for (FFrame& Pooled : PayloadPool)
		{
			if (Pooled.GetSharedReferenceCount() == 1)
			{
				Pooled = Fresh;
				break;
			}
		}
	}
	return Fresh;
}

void FRammpUIStreamCapture::ReleaseResources()
{
	ResetSlots();
	if (Converted || PayloadPool.Num() > 0 || Slots[0].Readback || Slots[1].Readback || Slots[2].Readback)
	{
		for (FSlot& Slot : Slots)
		{
			Slot.Readback.Reset();
			Slot.Size = FIntPoint::ZeroValue;
		}
		Converted.SafeRelease();
		PayloadPool.Empty();
	}
}

void FRammpUIStreamCapture::ResetSlots()
{
	for (FSlot& Slot : Slots)
	{
		Slot.bInFlight = false;
	}
	NumInFlight = 0;
	NextDueUs = 0;
}
