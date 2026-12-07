// RammpUIStreamInput.h

#pragma once

#include "CoreMinimal.h"
#include "HAL/CriticalSection.h"
#include "RammpUIStreamProtocol.h"
#include "Templates/SharedPointer.h"

class FRammpUIStreamApplication;
class SWindow;

/**
 * A remote viewer's pointer, from the UI streamer (RammpUIStreamProtocol.h), applied to RammpUI as a
 * mouse: a tap is a left click, a drag a drag, the wheel scrolls. A viewer on a touchscreen (a phone,
 * a tablet) sends its fingers instead, applied as touches, as RammpUI's own touchscreen's are: one
 * finger dragging a list scrolls it, as it does on the device, and two pinch.
 *
 * Positions come in 0..1 of the game window and go through Slate exactly as a real mouse's would,
 * with or without a window (-RenderOffScreen). While a remote gesture is under way the platform
 * application is wrapped with a cursor of its own, as Pixel Streaming does, so the real pointer is
 * never moved, and the wrapper is taken off again once the gesture is over.
 *
 * Events are applied on the game thread, in order, and a press and its release never in the same
 * frame: a UMG button sees a press and a release in one frame as no click at all.
 */
class FRammpUIStreamInput
{
public:
	FRammpUIStreamInput();
	~FRammpUIStreamInput();

	/** Any thread. Kind 'd' (left button down), 'm' (move) or 'u' (up); X, Y in 0..1 of the window. */
	void Pointer(TCHAR Kind, float X, float Y);
	/** Any thread. Kind 'd' (finger down), 'm' (moved) or 'u' (lifted) for finger Finger (0..MaxTouches-1); X, Y in 0..1. */
	void Touch(TCHAR Kind, int32 Finger, float X, float Y);
	/** Any thread. Steps wheel clicks at X, Y: positive scrolls down (the content moves up). */
	void Wheel(int32 Steps, float X, float Y);
	/** Any thread. Lets go of a held button and lifts every finger (the controller left mid-drag). */
	void Release();

	/** Game thread, every frame: applies what has arrived. */
	void Tick(const TSharedPtr<SWindow>& Window);
	/** Game thread: lets go and takes the wrapper off (shutting down). */
	void Shutdown();

	static constexpr int32 MaxWheelSteps = 20;
	/** Events waiting for the game thread; past this, moves and wheel steps are dropped (never a release). */
	static constexpr int32 MaxQueuedEvents = 256;

private:
	enum class EKind : uint8
	{
		Down,
		Move,
		Up,
		Wheel,
		Release,
		TouchDown,
		TouchMove,
		TouchUp,
	};
	struct FEvent
	{
		EKind	  Kind;
		FVector2D Pos; // 0..1 of the window
		int32	  Steps = 0;
		int32	  Finger = 0; // the touch kinds'
	};
	static bool IsPressOrLift(EKind Kind) { return Kind == EKind::Down || Kind == EKind::Up || Kind == EKind::Release || Kind == EKind::TouchDown || Kind == EKind::TouchUp; }
	static bool IsMove(EKind Kind) { return Kind == EKind::Move || Kind == EKind::TouchMove || Kind == EKind::Wheel; }
	/** Game thread: lifts every finger still down, where it last was. */
	void LiftAllFingers();

	void Enqueue(const FEvent& Event);
	/** Puts events Tick took back at the front -- unless a Release has cancelled them since. */
	void Requeue(const FEvent* Events, int32 Num, uint32 TakenAt);
	/** Game thread: where Pos (0..1) is on the screen, in Slate's screen pixels. */
	static FVector2D ToScreen(const SWindow& Window, const FVector2D& Pos);
	void			 Wrap(const TSharedPtr<SWindow>& Window);
	/** Game thread: whether a press can land now (on a Mac, once RammpUI is the active app). */
	bool ReadyToPress(SWindow& Window, double Now);
	void Unwrap();

	FCriticalSection Lock;
	TArray<FEvent>	 Queue;
	uint32			 Cancellations = 0; // under Lock: one more at each Release

	// Game thread only.
	TSharedPtr<FRammpUIStreamApplication> Wrapper;
	bool								  bWrapped = false;
	bool								  bButtonDown = false;
	/** Where each remote finger is down, in Slate's screen pixels; unset while it is up. */
	TOptional<FVector2D> Fingers[RammpUIStream::MaxTouches];
	double								  LastEventSeconds = 0.0;
	double								  ActivationRequestedSeconds = 0.0; // Mac: when RammpUI was brought to the front for a press
	bool								  bActivatedLastFrame = false;
	double								  ActivationRetryAfterSeconds = 0.0; // Mac: no activation before this, after one that did not take
};
