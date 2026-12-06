// Copyright Epic Games, Inc. All Rights Reserved.

#include "RammpUI.h"
#include "GeneralProjectSettings.h"
#include "Misc/CommandLine.h"
#include "Misc/CoreDelegates.h"
#include "Misc/Parse.h"
#include "Modules/ModuleManager.h"
#include "Engine/Engine.h"
#include "Containers/Ticker.h"
#include "Engine/GameViewportClient.h"
#include "RammpUIOffScreen.h"
#include "RammpUIStreamLink.h"
#include "Slate/SceneViewport.h"
#include "UnrealEngine.h"
#include "RammpUIStreamProtocol.h"

#ifndef RAMMPUI_VERSION
	#define RAMMPUI_VERSION "unknown"
#endif

/**
 * Stamps the build's git version (RammpUI.Build.cs) into the project settings, where the HUD reads it,
 * and, in a game, opens the link the UI streamer captures it through (RammpUIStreamLink.h).
 */
class FRammpUIModule : public FDefaultGameModuleImpl
{
public:
	virtual void StartupModule() override
	{
		// Not in the editor: its Project Settings page saves this object back to DefaultGame.ini, and
		// a build's version has no place in the checked-in config. A game, packaged or -game, shows it.
		if (!GIsEditor)
		{
			GetMutableDefault<UGeneralProjectSettings>()->ProjectVersion = TEXT(RAMMPUI_VERSION);
		}
		// A game only (packaged or -game): the editor's own windows are not the UI.
		if (!GIsEditor || IsRunningGame())
		{
			PostEngineInitHandle = FCoreDelegates::GetOnPostEngineInit().AddRaw(this, &FRammpUIModule::StartStreamLink);
			PreExitHandle = FCoreDelegates::OnEnginePreExit.AddRaw(this, &FRammpUIModule::StopStreamLink);
		}
	}

	virtual void ShutdownModule() override
	{
		FCoreDelegates::GetOnPostEngineInit().Remove(PostEngineInitHandle);
		FCoreDelegates::OnEnginePreExit.Remove(PreExitHandle);
		StopStreamLink();
	}

private:
	/**
	 * Off-screen, the size asked for with -ResX/-ResY: UE limits the window to the display its dummy
	 * video driver reports (1066x600 on Linux), so it comes out 1280x720. A resize once the window is up
	 * is not limited, so RammpUI asks for the size again then, as r.SetRes from the console does -- but
	 * without the console, so a Shipping build gets it too.
	 *
	 * Not at engine init: the window has no size yet (0x0), and a resize then left Slate's input aimed
	 * at the wrong widgets (a tap on the settings button went to the 3D view; seen on the Jetson). Once
	 * the viewport has a size of its own, the engine applies the request on its next tick, as it does
	 * the console's. The UI stream link holds frames back until the size has taken (RammpUIStreamLink).
	 */
	void ApplyOffScreenResolutionWhenReady()
	{
		const FIntPoint Size = RammpUIOffScreen::RequestedSize();
		if (Size == FIntPoint::ZeroValue)
		{
			return;
		}
		OffScreenResolutionTicker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Size](float) {
			const FSceneViewport* Viewport = GEngine && GEngine->GameViewport ? GEngine->GameViewport->GetGameViewport() : nullptr;
			if (!Viewport || Viewport->GetSizeXY().X <= 0 || Viewport->GetSizeXY().Y <= 0)
			{
				return true; // no window, or none with a size, yet
			}
			if (Viewport->GetSizeXY() != Size)
			{
				UE_LOG(LogTemp, Log, TEXT("RammpUI off-screen: the window came out %dx%d; asking for the %dx%d of -ResX/-ResY"),
					Viewport->GetSizeXY().X, Viewport->GetSizeXY().Y, Size.X, Size.Y);
				FSystemResolution::RequestResolutionChange(Size.X, Size.Y, EWindowMode::Windowed);
			}
			return false;
		}));
	}

	void StartStreamLink()
	{
		if (IsRunningCommandlet() || IsRunningDedicatedServer())
		{
			return;
		}
		ApplyOffScreenResolutionWhenReady();
		int32 Port = RammpUIStream::DefaultPort;
		FParse::Value(FCommandLine::Get(), TEXT("RammpUIStreamPort="), Port);
		StreamLink = FRammpUIStreamLink::Create(Port);
	}

	void StopStreamLink()
	{
		if (OffScreenResolutionTicker.IsValid())
		{
			FTSTicker::GetCoreTicker().RemoveTicker(OffScreenResolutionTicker);
			OffScreenResolutionTicker.Reset();
		}
		if (StreamLink)
		{
			StreamLink->Shutdown();
			StreamLink.Reset();
		}
	}

	TSharedPtr<FRammpUIStreamLink, ESPMode::ThreadSafe> StreamLink;
	FDelegateHandle										PostEngineInitHandle;
	FDelegateHandle										PreExitHandle;
	FTSTicker::FDelegateHandle							OffScreenResolutionTicker;
};

IMPLEMENT_PRIMARY_GAME_MODULE(FRammpUIModule, RammpUI, "RammpUI");
