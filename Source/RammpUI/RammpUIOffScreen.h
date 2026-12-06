// RammpUIOffScreen.h

#pragma once

#include "CoreMinimal.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

namespace RammpUIOffScreen
{
	/**
	 * The size RammpUI was asked to render at off-screen: -RenderOffScreen with -ResX and -ResY, else
	 * zero. Off-screen, UE's window is limited to the display its dummy video driver reports (1066x600
	 * on Linux), so -ResX=1080 -ResY=1920 alone comes out 1280x720; RammpUI applies the size itself once
	 * its window is up (FRammpUIModule), and the UI stream link holds back until it has taken.
	 */
	inline FIntPoint RequestedSize()
	{
		static const FIntPoint Size = [] {
			int32 X = 0, Y = 0;
			if (FParse::Param(FCommandLine::Get(), TEXT("RenderOffScreen")) && FParse::Value(FCommandLine::Get(), TEXT("ResX="), X)
				&& FParse::Value(FCommandLine::Get(), TEXT("ResY="), Y) && X > 0 && Y > 0)
			{
				return FIntPoint(X, Y);
			}
			return FIntPoint::ZeroValue;
		}();
		return Size;
	}
} // namespace RammpUIOffScreen
