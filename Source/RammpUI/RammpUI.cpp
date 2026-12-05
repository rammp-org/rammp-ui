// Copyright Epic Games, Inc. All Rights Reserved.

#include "RammpUI.h"
#include "GeneralProjectSettings.h"
#include "Misc/CommandLine.h"
#include "Misc/CoreDelegates.h"
#include "Misc/Parse.h"
#include "Modules/ModuleManager.h"
#include "RammpUIStreamLink.h"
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
	void StartStreamLink()
	{
		if (IsRunningCommandlet() || IsRunningDedicatedServer())
		{
			return;
		}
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
