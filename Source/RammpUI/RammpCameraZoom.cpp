// RammpCameraZoom.cpp

#include "RammpCameraZoom.h"

#include "EngineUtils.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "UObject/UnrealType.h"

DEFINE_LOG_CATEGORY_STATIC(LogRammpZoom, Log, All);

namespace RammpCameraZoom
{
	// BPI_Zoomable's functions, and their parameters.
	static const FName GetZoomName(TEXT("GetZoom"));
	static const FName SetZoomName(TEXT("SetZoom"));
	static const FName ResetZoomName(TEXT("ResetZoom"));
	static const FName ZoomParam(TEXT("Zoom"));
	static const FName NewZoomParam(TEXT("NewZoom"));
	// OrbitBlueprint's flag for easing its zoom and pan back to the middle.
	static const FName PinchEaseName(TEXT("PinchEase"));

	/** A Blueprint function's parameters, set up and torn down around one call. */
	struct FParams
	{
		UFunction*	   Function;
		TArray<uint8> Buffer;

		explicit FParams(UFunction* InFunction)
			: Function(InFunction)
		{
			Buffer.SetNumZeroed(FMath::Max<int32>(Function->ParmsSize, 1));
			for (TFieldIterator<FProperty> It(Function); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
			{
				It->InitializeValue_InContainer(Buffer.GetData());
			}
		}
		~FParams()
		{
			for (TFieldIterator<FProperty> It(Function); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
			{
				It->DestroyValue_InContainer(Buffer.GetData());
			}
		}

		/** The number parameter Name (a Blueprint float is a double), as a float. */
		bool Get(FName Name, float& OutValue) const
		{
			const FProperty* Property = Function->FindPropertyByName(Name);
			if (const FDoubleProperty* AsDouble = CastField<FDoubleProperty>(Property))
			{
				OutValue = static_cast<float>(AsDouble->GetPropertyValue_InContainer(Buffer.GetData()));
				return true;
			}
			if (const FFloatProperty* AsFloat = CastField<FFloatProperty>(Property))
			{
				OutValue = AsFloat->GetPropertyValue_InContainer(Buffer.GetData());
				return true;
			}
			return false;
		}

		bool Set(FName Name, float Value)
		{
			FProperty* Property = Function->FindPropertyByName(Name);
			if (FDoubleProperty* AsDouble = CastField<FDoubleProperty>(Property))
			{
				AsDouble->SetPropertyValue_InContainer(Buffer.GetData(), Value);
				return true;
			}
			if (FFloatProperty* AsFloat = CastField<FFloatProperty>(Property))
			{
				AsFloat->SetPropertyValue_InContainer(Buffer.GetData(), Value);
				return true;
			}
			return false;
		}
	};
} // namespace RammpCameraZoom

using namespace RammpCameraZoom;

// ── URammpCameraZoomComponent ──────────────────────────

URammpCameraZoomComponent::URammpCameraZoomComponent()
{
	// After the camera's own tick, which is where OrbitBlueprint eases its zoom.
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.TickGroup = TG_PostUpdateWork;
}

bool URammpCameraZoomComponent::IsZoomable(const AActor* Actor)
{
	return Actor && Actor->FindFunction(GetZoomName) && Actor->FindFunction(SetZoomName);
}

void URammpCameraZoomComponent::BeginPlay()
{
	Super::BeginPlay();
	float Zoom = 0.0f;
	if (ReadZoom(Zoom))
	{
		HeldZoom = Zoom;
	}
}

bool URammpCameraZoomComponent::ReadZoom(float& OutZoom) const
{
	AActor*	   Owner = GetOwner();
	UFunction* Function = Owner ? Owner->FindFunction(GetZoomName) : nullptr;
	if (!Function)
	{
		return false;
	}
	FParams Params(Function);
	Owner->ProcessEvent(Function, Params.Buffer.GetData());
	return Params.Get(ZoomParam, OutZoom);
}

void URammpCameraZoomComponent::WriteZoom(float Zoom) const
{
	AActor*	   Owner = GetOwner();
	UFunction* Function = Owner ? Owner->FindFunction(SetZoomName) : nullptr;
	if (!Function)
	{
		return;
	}
	FParams Params(Function);
	if (Params.Set(NewZoomParam, Zoom))
	{
		Owner->ProcessEvent(Function, Params.Buffer.GetData());
	}
}

float URammpCameraZoomComponent::GetCameraZoom_Implementation() const
{
	float Zoom = 0.0f;
	ReadZoom(Zoom);
	return Zoom;
}

void URammpCameraZoomComponent::SetCameraZoom_Implementation(float Zoom)
{
	Zoom = FMath::Clamp(Zoom, 0.0f, 1.0f);
	WriteZoom(Zoom);
	HeldZoom = Zoom;
}

void URammpCameraZoomComponent::ResetCameraZoom_Implementation()
{
	AActor*	   Owner = GetOwner();
	UFunction* Function = Owner ? Owner->FindFunction(ResetZoomName) : nullptr;
	if (Function && Function->ParmsSize == 0)
	{
		Owner->ProcessEvent(Function, nullptr);
	}
	float Zoom = 0.0f;
	if (ReadZoom(Zoom))
	{
		HeldZoom = Zoom;
	}
}

void URammpCameraZoomComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	AActor*				 Owner = GetOwner();
	const FBoolProperty* PinchEase = Owner ? FindFProperty<FBoolProperty>(Owner->GetClass(), PinchEaseName) : nullptr;
	float				 Zoom = 0.0f;
	if (!PinchEase || !ReadZoom(Zoom))
	{
		return;
	}
	const bool bEasing = PinchEase->GetPropertyValue_InContainer(Owner);
	if (!bHoldZoom || !bEasing || HeldZoom < 0.0f)
	{
		// Not easing: whatever moved the zoom (a pinch, the controls) is where it is now.
		HeldZoom = Zoom;
		return;
	}
	// Easing back: undo what this frame's easing did to the zoom, and leave the pan to ease.
	if (!FMath::IsNearlyEqual(Zoom, HeldZoom, 0.0001f))
	{
		WriteZoom(HeldZoom);
	}
}

// ── URammpCameraZoomSubsystem ──────────────────────────

bool URammpCameraZoomSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	return World && (World->WorldType == EWorldType::Game || World->WorldType == EWorldType::PIE) && Super::ShouldCreateSubsystem(Outer);
}

void URammpCameraZoomSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	for (TActorIterator<AActor> It(&InWorld); It; ++It)
	{
		Adapt(*It);
	}
	SpawnedHandle = InWorld.AddOnActorSpawnedHandler(FOnActorSpawned::FDelegate::CreateUObject(this, &URammpCameraZoomSubsystem::Adapt));
}

void URammpCameraZoomSubsystem::Deinitialize()
{
	if (UWorld* World = GetWorld(); World && SpawnedHandle.IsValid())
	{
		World->RemoveOnActorSpawnedHandler(SpawnedHandle);
	}
	SpawnedHandle.Reset();
	Super::Deinitialize();
}

void URammpCameraZoomSubsystem::Adapt(AActor* Actor)
{
	if (!URammpCameraZoomComponent::IsZoomable(Actor) || Actor->FindComponentByClass<URammpCameraZoomComponent>())
	{
		return;
	}
	URammpCameraZoomComponent* Component = NewObject<URammpCameraZoomComponent>(Actor, TEXT("RammpCameraZoom"));
	Component->RegisterComponent();
	UE_LOG(LogRammpZoom, Log, TEXT("Zoom controls connected to %s"), *Actor->GetName());
}
