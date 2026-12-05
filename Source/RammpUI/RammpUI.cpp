// Copyright Epic Games, Inc. All Rights Reserved.

#include "RammpUI.h"
#include "GeneralProjectSettings.h"
#include "Misc/CommandLine.h"
#include "Misc/CoreDelegates.h"
#include "Misc/Parse.h"
#include "Modules/ModuleManager.h"
#include "Engine/Engine.h"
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
	 * video driver reports (1066x600 on Linux), so it comes out 1280x720. A resize once the engine is up
	 * is not limited -- as r.SetRes does it, but without the console, so a Shipping build gets it too.
	 * Before the first map loads, so the first frame is already the size asked for.
	 */
	void ApplyOffScreenResolution()
	{
		const FIntPoint Size = RammpUIOffScreen::RequestedSize();
		FSceneViewport* Viewport = GEngine && GEngine->GameViewport ? GEngine->GameViewport->GetGameViewport() : nullptr;
		if (Size == FIntPoint::ZeroValue || !Viewport)
		{
			return;
		}
		if (Viewport->GetSizeXY() == Size)
		{
			return;
		}
		UE_LOG(LogTemp, Log, TEXT("RammpUI off-screen: the window came out %dx%d; resizing it to the %dx%d asked for"),
			Viewport->GetSizeXY().X, Viewport->GetSizeXY().Y, Size.X, Size.Y);
		// The engine's record of the resolution, and r.SetRes, say the same, so nothing that applies
		// r.SetRes later (any console variable change does) puts the old size back.
		GSystemResolution.ResX = Size.X;
		GSystemResolution.ResY = Size.Y;
		GSystemResolution.WindowMode = EWindowMode::Windowed;
		FSystemResolution::RequestResolutionChange(Size.X, Size.Y, EWindowMode::Windowed);
		Viewport->ResizeFrame(Size.X, Size.Y, EWindowMode::Windowed);
	}

	void StartStreamLink()
	{
		if (IsRunningCommandlet() || IsRunningDedicatedServer())
		{
			return;
		}
		ApplyOffScreenResolution();
		int32 Port = RammpUIStream::DefaultPort;
		FParse::Value(FCommandLine::Get(), TEXT("RammpUIStreamPort="), Port);
		StreamLink = FRammpUIStreamLink::Create(Port);
	}

	void StopStreamLink()
	{
		if (StreamLink)
		{
			StreamLink->Shutdown();
			StreamLink.Reset();
		}
	}

	TSharedPtr<FRammpUIStreamLink, ESPMode::ThreadSafe> StreamLink;
	FDelegateHandle										PostEngineInitHandle;
	FDelegateHandle										PreExitHandle;
};

IMPLEMENT_PRIMARY_GAME_MODULE(FRammpUIModule, RammpUI, "RammpUI");
