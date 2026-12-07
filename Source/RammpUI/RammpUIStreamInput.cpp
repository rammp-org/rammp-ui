// RammpUIStreamInput.cpp

#include "RammpUIStreamInput.h"

#include "Framework/Application/SlateApplication.h"
#include "GenericPlatform/GenericApplication.h"
#include "GenericPlatform/GenericPlatformInputDeviceMapper.h"
#include "GenericPlatform/ICursor.h"
#include "HAL/PlatformTime.h"
#include "HAL/PlatformApplicationMisc.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeLock.h"
#include "Layout/WidgetPath.h"
#include "Widgets/SWindow.h"

#if PLATFORM_MAC
	#include "Mac/MacPlatformApplicationMisc.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogRammpUIStreamInput, Log, All);

namespace RammpUIStreamInput
{
	/** A cursor that is only a position: where the remote pointer is. The real one is never moved. */
	class FRemoteCursor : public ICursor
	{
	public:
		virtual FVector2D		   GetPosition() const override { return Position; }
		virtual void			   SetPosition(const int32 X, const int32 Y) override { Position = FVector2D(X, Y); }
		virtual void			   SetType(const EMouseCursor::Type InNewCursor) override {}
		virtual EMouseCursor::Type GetType() const override { return EMouseCursor::Default; }
		virtual void			   GetSize(int32& Width, int32& Height) const override { Width = Height = 0; }
		virtual void			   Show(bool bShow) override {}
		virtual void			   Lock(const RECT* const Bounds) override {}
		virtual void			   SetTypeShape(EMouseCursor::Type InCursorType, void* CursorHandle) override {}

	private:
		FVector2D Position = FVector2D::ZeroVector;
	};

	/** For the Verbose log: the widget a position is over, innermost first. */
	static FString DescribeUnder(const FVector2D& Screen)
	{
		FSlateApplication& Slate = FSlateApplication::Get();
		const FWidgetPath  Path = Slate.LocateWindowUnderMouse(Screen, Slate.GetInteractiveTopLevelWindows());
		TArray<FString>	   Names;
		for (int32 Index = Path.Widgets.Num() - 1; Index >= 0 && Names.Num() < 4; --Index)
		{
			Names.Add(Path.Widgets[Index].Widget->GetTypeAsString());
		}
		return Names.Num() ? FString::Join(Names, TEXT(" < ")) : TEXT("nothing");
	}

	/** For the Verbose log: who has the mouse captured, if anyone (it gets every press). */
	static FString DescribeCaptor()
	{
		FSlateApplication&				   Slate = FSlateApplication::Get();
		const TSharedPtr<const FSlateUser> User = Slate.GetCursorUser();
		if (!User || !User->HasCapture(FSlateApplication::CursorPointerIndex))
		{
			return FString();
		}
		const TArray<TSharedRef<SWidget>> Captors = User->GetCaptorWidgets();
		return FString::Printf(TEXT("; captured by %s, which gets it"), Captors.Num() ? *Captors.Last()->GetTypeAsString() : TEXT("?"));
	}

	/** The user and device a touchscreen's touches come from: controller 0's, as the Linux application
	 *  sends its touchscreen's (FLinuxApplication: OnTouchStarted(..., 0)), so a remote finger is the
	 *  same Slate user's as a finger on the device. */
	static void TouchSource(FPlatformUserId& User, FInputDeviceId& Device)
	{
		IPlatformInputDeviceMapper::Get().RemapControllerIdToPlatformUserAndDevice(0, User, Device);
	}

	/** The wrapper is taken off this long after the last remote event, once no button is held. */
	constexpr double UnwrapAfterSeconds = 0.5;
} // namespace RammpUIStreamInput

using namespace RammpUIStreamInput;

/**
 * The platform application as it is, but with the remote cursor: what Slate reads as the mouse's
 * position while a remote gesture is under way. Everything else goes to the real application, so
 * windows, the touchscreen and the keyboard carry on. Pixel Streaming's FPixelStreaming2ApplicationWrapper
 * does the same.
 */
class FRammpUIStreamApplication : public GenericApplication
{
public:
	explicit FRammpUIStreamApplication(const TSharedPtr<GenericApplication>& InWrapped)
		: GenericApplication(MakeShared<FRemoteCursor>())
		, Wrapped(InWrapped)
	{
	}

	TSharedPtr<GenericApplication> Wrapped;
	TWeakPtr<SWindow>			   TargetWindow;

	// The remote cursor is over the target window, and only it.
	virtual bool					   IsMouseAttached() const override { return true; }
	virtual bool					   IsCursorDirectlyOverSlateWindow() const override { return true; }
	virtual TSharedPtr<FGenericWindow> GetWindowUnderCursor() override
	{
		if (const TSharedPtr<SWindow> Window = TargetWindow.Pin())
		{
			return Window->GetNativeWindow();
		}
		return Wrapped->GetWindowUnderCursor();
	}

	// The rest is the real application's.
	virtual void					   SetMessageHandler(const TSharedRef<FGenericApplicationMessageHandler>& InMessageHandler) override { Wrapped->SetMessageHandler(InMessageHandler); }
	virtual void					   SetAccessibleMessageHandler(const TSharedRef<FGenericAccessibleMessageHandler>& InHandler) override { Wrapped->SetAccessibleMessageHandler(InHandler); }
	virtual void					   PollGameDeviceState(const float TimeDelta) override { Wrapped->PollGameDeviceState(TimeDelta); }
	virtual void					   PumpMessages(const float TimeDelta) override { Wrapped->PumpMessages(TimeDelta); }
	virtual void					   ProcessDeferredEvents(const float TimeDelta) override { Wrapped->ProcessDeferredEvents(TimeDelta); }
	virtual void					   Tick(const float TimeDelta) override { Wrapped->Tick(TimeDelta); }
	virtual TSharedRef<FGenericWindow> MakeWindow() override { return Wrapped->MakeWindow(); }
	virtual void					   InitializeWindow(const TSharedRef<FGenericWindow>& Window, const TSharedRef<FGenericWindowDefinition>& InDefinition, const TSharedPtr<FGenericWindow>& InParent, const bool bShowImmediately) override
	{
		Wrapped->InitializeWindow(Window, InDefinition, InParent, bShowImmediately);
	}
	virtual void			   SetCapture(const TSharedPtr<FGenericWindow>& InWindow) override { Wrapped->SetCapture(InWindow); }
	virtual void*			   GetCapture(void) const override { return Wrapped->GetCapture(); }
	virtual FModifierKeysState GetModifierKeys() const override { return Wrapped->GetModifierKeys(); }
	virtual bool			   IsMinimized() const override { return Wrapped->IsMinimized(); }
	virtual void			   SetHighPrecisionMouseMode(const bool Enable, const TSharedPtr<FGenericWindow>& InWindow) override { Wrapped->SetHighPrecisionMouseMode(Enable, InWindow); }
	virtual bool			   IsUsingHighPrecisionMouseMode() const override { return Wrapped->IsUsingHighPrecisionMouseMode(); }
	virtual bool			   IsUsingTrackpad() const override { return Wrapped->IsUsingTrackpad(); }
	virtual bool			   IsGamepadAttached() const override { return Wrapped->IsGamepadAttached(); }
	virtual void			   RegisterConsoleCommandListener(const FOnConsoleCommandListener& InListener) override { Wrapped->RegisterConsoleCommandListener(InListener); }
	virtual void			   AddPendingConsoleCommand(const FString& InCommand) override { Wrapped->AddPendingConsoleCommand(InCommand); }
	virtual FPlatformRect	   GetWorkArea(const FPlatformRect& CurrentWindow) const override { return Wrapped->GetWorkArea(CurrentWindow); }
	virtual bool			   TryCalculatePopupWindowPosition(const FPlatformRect& InAnchor, const FVector2D& InSize, const FVector2D& ProposedPlacement, const EPopUpOrientation::Type Orientation, FVector2D* const CalculatedPopUpPosition) const override
	{
		return Wrapped->TryCalculatePopupWindowPosition(InAnchor, InSize, ProposedPlacement, Orientation, CalculatedPopUpPosition);
	}
	virtual void						GetInitialDisplayMetrics(FDisplayMetrics& OutDisplayMetrics) const override { Wrapped->GetInitialDisplayMetrics(OutDisplayMetrics); }
	virtual EWindowTitleAlignment::Type GetWindowTitleAlignment() const override { return Wrapped->GetWindowTitleAlignment(); }
	virtual EWindowTransparency			GetWindowTransparencySupport() const override { return Wrapped->GetWindowTransparencySupport(); }
	virtual void						DestroyApplication() override { Wrapped->DestroyApplication(); }
	virtual IInputInterface*			GetInputInterface() override { return Wrapped->GetInputInterface(); }
	virtual ITextInputMethodSystem*		GetTextInputMethodSystem() override { return Wrapped->GetTextInputMethodSystem(); }
	virtual void						SendAnalytics(IAnalyticsProvider* Provider) override { Wrapped->SendAnalytics(Provider); }
	virtual bool						SupportsSystemHelp() const override { return Wrapped->SupportsSystemHelp(); }
	virtual bool						RequiresPerWindowTooltips() const override { return Wrapped->RequiresPerWindowTooltips(); }
	virtual void						ShowSystemHelp() override { Wrapped->ShowSystemHelp(); }
	virtual bool						ApplicationLicenseValid(FPlatformUserId PlatformUser) override { return Wrapped->ApplicationLicenseValid(PlatformUser); }
	virtual bool						IsAllowedToRender() const override { return Wrapped->IsAllowedToRender(); }
	virtual void						FinishedInputThisFrame() override { Wrapped->FinishedInputThisFrame(); }
};

FRammpUIStreamInput::FRammpUIStreamInput() = default;

FRammpUIStreamInput::~FRammpUIStreamInput() = default;

void FRammpUIStreamInput::Pointer(TCHAR Kind, float X, float Y)
{
	const EKind K = Kind == TEXT('d') ? EKind::Down : Kind == TEXT('u') ? EKind::Up
																		: EKind::Move;
	Enqueue({ K, FVector2D(FMath::Clamp(X, 0.f, 1.f), FMath::Clamp(Y, 0.f, 1.f)), 0 });
}

void FRammpUIStreamInput::Touch(TCHAR Kind, int32 Finger, float X, float Y)
{
	if (Finger < 0 || Finger >= RammpUIStream::MaxTouches || (Kind != TEXT('d') && Kind != TEXT('m') && Kind != TEXT('u')))
	{
		return; // a sixth finger, or a broken client's
	}
	const EKind K = Kind == TEXT('d') ? EKind::TouchDown : Kind == TEXT('u') ? EKind::TouchUp
																			 : EKind::TouchMove;
	FEvent		Event{ K, FVector2D(FMath::Clamp(X, 0.f, 1.f), FMath::Clamp(Y, 0.f, 1.f)), 0 };
	Event.Finger = Finger;
	Enqueue(Event);
}

void FRammpUIStreamInput::Wheel(int32 Steps, float X, float Y)
{
	if (Steps != 0)
	{
		Enqueue({ EKind::Wheel, FVector2D(FMath::Clamp(X, 0.f, 1.f), FMath::Clamp(Y, 0.f, 1.f)), FMath::Clamp(Steps, -MaxWheelSteps, MaxWheelSteps) });
	}
}

void FRammpUIStreamInput::Release()
{
	// The controller has gone, or given up control: what it still had queued is cancelled -- its clicks
	// must not go on landing after it -- and a release lets go of whatever it held.
	FScopeLock ScopeLock(&Lock);
	Queue.Reset();
	Queue.Add({ EKind::Release, FVector2D::ZeroVector, 0 });
	++Cancellations;
}

void FRammpUIStreamInput::Requeue(const FEvent* Events, int32 Num, uint32 TakenAt)
{
	FScopeLock ScopeLock(&Lock);
	if (Cancellations == TakenAt)
	{
		Queue.Insert(Events, Num, 0);
	}
	// else: cancelled since they were taken; dropped with the rest
}

void FRammpUIStreamInput::Enqueue(const FEvent& Event)
{
	FScopeLock ScopeLock(&Lock);
	// A move that follows a move replaces it: only where the pointer is now matters, and a viewer on a
	// slow frame rate would otherwise build a backlog of them.
	if (Event.Kind == EKind::Move && Queue.Num() > 0 && Queue.Last().Kind == EKind::Move)
	{
		Queue.Last() = Event;
		return;
	}
	// The same for a finger, among the other fingers' moves since the last press or lift: two fingers
	// moving together interleave, and each one's latest position is all that matters.
	if (Event.Kind == EKind::TouchMove)
	{
		for (int32 Index = Queue.Num() - 1; Index >= 0 && IsMove(Queue[Index].Kind); --Index)
		{
			if (Queue[Index].Kind == EKind::TouchMove && Queue[Index].Finger == Event.Finger)
			{
				Queue[Index].Pos = Event.Pos;
				return;
			}
		}
	}
	if (Queue.Num() >= MaxQueuedEvents)
	{
		// A flood (the game thread stalled): moves and wheel steps go first, being stale by now. A
		// release is always kept -- dropped, a press would stay held, and the remote cursor with it.
		Queue.RemoveAll([](const FEvent& Queued) { return IsMove(Queued.Kind); });
		const bool bTerminal = Event.Kind == EKind::Up || Event.Kind == EKind::Release || Event.Kind == EKind::TouchUp;
		if ((Queue.Num() >= MaxQueuedEvents && !bTerminal) || Queue.Num() >= 2 * MaxQueuedEvents)
		{
			return; // (twice the bound even for releases: past that it is a client sending nothing else)
		}
	}
	Queue.Add(Event);
}

FVector2D FRammpUIStreamInput::ToScreen(const SWindow& Window, const FVector2D& Pos)
{
	const FVector2D Origin = FVector2D(Window.GetPositionInScreen());
	const FVector2D Size = FVector2D(Window.GetSizeInScreen());
	return Origin + FVector2D(Pos.X * FMath::Max(Size.X - 1.0, 0.0), Pos.Y * FMath::Max(Size.Y - 1.0, 0.0));
}

void FRammpUIStreamInput::Wrap(const TSharedPtr<SWindow>& Window)
{
	if (bWrapped)
	{
		Wrapper->TargetWindow = Window;
		return;
	}
	// Wrapped only while it is off: what Slate has now is the real application (a wrapper is never
	// stacked on our own, or unwrapping would put back a wrapper instead of the real one).
	FSlateApplication&					 Slate = FSlateApplication::Get();
	const TSharedPtr<GenericApplication> Real = Slate.GetPlatformApplication();
	if (!Wrapper.IsValid() || Wrapper->Wrapped != Real)
	{
		Wrapper = MakeShared<FRammpUIStreamApplication>(Real);
	}
	Wrapper->TargetWindow = Window;
	Slate.OverridePlatformApplication(Wrapper);
	bWrapped = true;
	UE_LOG(LogRammpUIStreamInput, Verbose, TEXT("remote cursor on"));
}

void FRammpUIStreamInput::Unwrap()
{
	if (bWrapped && Wrapper.IsValid() && FSlateApplication::IsInitialized())
	{
		FSlateApplication& Slate = FSlateApplication::Get();
		// Only if ours is still the one installed: if something else has replaced it since, leave theirs.
		if (Slate.GetPlatformApplication() == Wrapper)
		{
			Slate.OverridePlatformApplication(Wrapper->Wrapped);
			UE_LOG(LogRammpUIStreamInput, Verbose, TEXT("remote cursor off: the real pointer is back"));
		}
	}
	bWrapped = false;
}

bool FRammpUIStreamInput::ReadyToPress(SWindow& Window, double Now)
{
#if PLATFORM_MAC
	// On a Mac, a press on the window of an app in the background makes Slate activate it
	// (RoutePointerDownEvent), and the activation, which macOS delivers a frame or more later, releases
	// the pressed button's mouse capture (ProcessWindowActivatedEvent): the tap is lost, a hover only.
	// A viewer's browser on the same Mac takes the focus with every click, so every tap would be. So:
	// bring RammpUI to the front first, and press once macOS has made its window the key window (and a
	// frame more, for Slate to take the activation in).
	//
	// Not off-screen (no window to activate), and not again for a while after an activation that did
	// not take within a second: every tap would wait a second and pull the focus from whatever the
	// person at the Mac is doing.
	static const bool bOffScreen = FParse::Param(FCommandLine::Get(), TEXT("RenderOffScreen"));
	if (bOffScreen || Now < ActivationRetryAfterSeconds)
	{
		return true;
	}
	if (FMacPlatformApplicationMisc::GetActiveWindowPtr() == nullptr)
	{
		if (ActivationRequestedSeconds == 0.0)
		{
			FPlatformApplicationMisc::ActivateApplication();
			Window.BringToFront(true);
			ActivationRequestedSeconds = Now;
			UE_LOG(LogRammpUIStreamInput, Verbose, TEXT("RammpUI is in the background: brought to the front, the press waits"));
		}
		if (Now - ActivationRequestedSeconds < 1.0)
		{
			return false;
		}
		UE_LOG(LogRammpUIStreamInput, Warning, TEXT("RammpUI did not become the active app within a second; remote taps are pressed without it for 30 s (on a Mac, the first one may be lost)"));
		ActivationRetryAfterSeconds = Now + 30.0;
	}
	else if (ActivationRequestedSeconds != 0.0 && !bActivatedLastFrame)
	{
		bActivatedLastFrame = true;
		return false;
	}
	ActivationRequestedSeconds = 0.0;
	bActivatedLastFrame = false;
#endif
	return true;
}

void FRammpUIStreamInput::Tick(const TSharedPtr<SWindow>& Window)
{
	check(IsInGameThread());
	TArray<FEvent> Events;
	uint32		   TakenAt = 0;
	{
		FScopeLock ScopeLock(&Lock);
		// Up to and including the first press or release (a finger's too): the next one waits for the
		// next frame.
		int32 Take = 0;
		while (Take < Queue.Num())
		{
			if (IsPressOrLift(Queue[Take++].Kind))
			{
				break;
			}
		}
		Events.Append(Queue.GetData(), Take);
		TakenAt = Cancellations;
		Queue.RemoveAt(0, Take, EAllowShrinking::No);
	}

	const double Now = FPlatformTime::Seconds();
	if (Events.Num() == 0)
	{
		if (bWrapped && !bButtonDown && Now - LastEventSeconds > UnwrapAfterSeconds)
		{
			Unwrap();
		}
		return;
	}
	if (!Window.IsValid() || !FSlateApplication::IsInitialized())
	{
		// No game window (yet, or for a moment): nothing to aim at. Kept for when there is one, so a
		// release is not lost; Enqueue's bound still applies to what follows.
		Requeue(Events.GetData(), Events.Num(), TakenAt);
		return;
	}
	LastEventSeconds = Now;

	FSlateApplication&				 Slate = FSlateApplication::Get();
	const TSharedPtr<FGenericWindow> Native = Window->GetNativeWindow();
	// Where the remote pointer was before this tick: a press must come a frame after the pointer got
	// there, even when an earlier event of this same tick put it there.
	const bool		bWrappedAtStart = bWrapped;
	const FIntPoint PointerAtStart = bWrapped ? FIntPoint(Wrapper->Cursor->GetPosition().IntPoint()) : FIntPoint(MIN_int32, MIN_int32);
	for (int32 Index = 0; Index < Events.Num(); ++Index)
	{
		const FEvent& Event = Events[Index];
		if (Event.Kind == EKind::Release)
		{
			if (bButtonDown && bWrapped)
			{
				Slate.OnMouseUp(EMouseButtons::Left, Wrapper->Cursor->GetPosition());
			}
			bButtonDown = false;
			LiftAllFingers();
			continue;
		}
		if (Event.Kind == EKind::TouchDown || Event.Kind == EKind::TouchMove || Event.Kind == EKind::TouchUp)
		{
			// A finger: through Slate's touch entry points, as the device's own touchscreen delivers them
			// (no remote cursor: a touch carries its own position). Index Finger is the touch's, as the
			// screen's first finger is 0, so what follows one finger on the device follows this one.
			if (Event.Kind == EKind::TouchDown && !ReadyToPress(*Window, Now))
			{
				Requeue(Events.GetData() + Index, Events.Num() - Index, TakenAt);
				return;
			}
			const FVector2D		  Screen = ToScreen(*Window, Event.Pos);
			TOptional<FVector2D>& At = Fingers[Event.Finger];
			FPlatformUserId		  User;
			FInputDeviceId		  Device;
			TouchSource(User, Device);
			switch (Event.Kind)
			{
				case EKind::TouchDown:
					if (!At.IsSet())
					{
						Slate.OnTouchStarted(Native, Screen, 1.0f, Event.Finger, User, Device);
						At = Screen;
						UE_LOG(LogRammpUIStreamInput, Verbose, TEXT("finger %d down at %s, under it %s"), Event.Finger, *Screen.ToString(),
							UE_LOG_ACTIVE(LogRammpUIStreamInput, Verbose) ? *DescribeUnder(Screen) : TEXT(""));
					}
					break;
				case EKind::TouchMove:
					if (At.IsSet() && !At->Equals(Screen))
					{
						Slate.OnTouchMoved(Screen, 1.0f, Event.Finger, User, Device);
						At = Screen;
					}
					break;
				default: // up
					if (At.IsSet())
					{
						Slate.OnTouchEnded(Screen, Event.Finger, User, Device);
						At.Reset();
						UE_LOG(LogRammpUIStreamInput, Verbose, TEXT("finger %d up at %s"), Event.Finger, *Screen.ToString());
					}
					break;
			}
			continue;
		}
		Wrap(Window);
		const FVector2D Screen = ToScreen(*Window, Event.Pos);
		const FIntPoint At(FMath::RoundToInt(Screen.X), FMath::RoundToInt(Screen.Y));
		const bool		bMoved = !bWrappedAtStart || PointerAtStart != At;
		Wrapper->Cursor->SetPosition(At.X, At.Y);
		Slate.OnMouseMove(); // Slate reads the position from the (remote) cursor
		if (Event.Kind == EKind::Down && !ReadyToPress(*Window, Now))
		{
			Requeue(Events.GetData() + Index, Events.Num() - Index, TakenAt);
			return;
		}
		if (Event.Kind == EKind::Down && bMoved)
		{
			// A tap arrives as a press where the pointer has not been. As a real mouse's, the pointer
			// gets there a frame before the press: pressed in the frame it arrived, the first tap after
			// RammpUI started was lost (seen on a Mac), and moving first a frame early fixed it.
			Requeue(Events.GetData() + Index, Events.Num() - Index, TakenAt);
			return;
		}
		switch (Event.Kind)
		{
			case EKind::Down:
				if (!bButtonDown)
				{
					// A widget with the mouse captured (the game viewport, from launch) gets the press
					// wherever it lands, as a real mouse's would: logged, since the tap then does nothing else.
					const FString Captor = UE_LOG_ACTIVE(LogRammpUIStreamInput, Verbose) ? DescribeCaptor() : FString();
					const bool	  bHandled = Slate.OnMouseDown(Native, EMouseButtons::Left, Screen);
					bButtonDown = true;
					UE_LOG(LogRammpUIStreamInput, Verbose, TEXT("down at %s (%.3f, %.3f of window at %s, %s): %s, under it %s%s"),
						*Screen.ToString(), Event.Pos.X, Event.Pos.Y, *FVector2D(Window->GetPositionInScreen()).ToString(),
						*FVector2D(Window->GetSizeInScreen()).ToString(), bHandled ? TEXT("handled") : TEXT("not handled"), UE_LOG_ACTIVE(LogRammpUIStreamInput, Verbose) ? *DescribeUnder(Screen) : TEXT(""), *Captor);
				}
				break;
			case EKind::Up:
				if (bButtonDown)
				{
					const FString Captor = UE_LOG_ACTIVE(LogRammpUIStreamInput, Verbose) ? DescribeCaptor() : FString();
					const bool	  bHandled = Slate.OnMouseUp(EMouseButtons::Left, Screen);
					bButtonDown = false;
					UE_LOG(LogRammpUIStreamInput, Verbose, TEXT("up at %s: %s%s"), *Screen.ToString(), bHandled ? TEXT("handled") : TEXT("not handled"), *Captor);
				}
				break;
			case EKind::Wheel:
				// Positive steps scroll down: a negative wheel delta, as a real wheel turned towards you.
				Slate.OnMouseWheel(-static_cast<float>(Event.Steps), Screen);
				break;
			default:
				break;
		}
	}
}

void FRammpUIStreamInput::Shutdown()
{
	check(IsInGameThread());
	{
		FScopeLock ScopeLock(&Lock);
		Queue.Reset();
	}
	if (bButtonDown && bWrapped && FSlateApplication::IsInitialized())
	{
		FSlateApplication::Get().OnMouseUp(EMouseButtons::Left, Wrapper->Cursor->GetPosition());
	}
	bButtonDown = false;
	LiftAllFingers();
	Unwrap();
	Wrapper.Reset();
}

void FRammpUIStreamInput::LiftAllFingers()
{
	for (int32 Finger = 0; Finger < RammpUIStream::MaxTouches; ++Finger)
	{
		if (Fingers[Finger].IsSet())
		{
			if (FSlateApplication::IsInitialized())
			{
				FPlatformUserId User;
				FInputDeviceId	Device;
				TouchSource(User, Device);
				FSlateApplication::Get().OnTouchEnded(Fingers[Finger].GetValue(), Finger, User, Device);
			}
			Fingers[Finger].Reset();
		}
	}
}
