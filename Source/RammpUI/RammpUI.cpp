// Copyright Epic Games, Inc. All Rights Reserved.

#include "RammpUI.h"
#include "GeneralProjectSettings.h"
#include "Modules/ModuleManager.h"

#ifndef RAMMPUI_VERSION
#define RAMMPUI_VERSION "unknown"
#endif

/** Stamps the build's git version (RammpUI.Build.cs) into the project settings, where the HUD reads it. */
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
	}
};

IMPLEMENT_PRIMARY_GAME_MODULE(FRammpUIModule, RammpUI, "RammpUI");
