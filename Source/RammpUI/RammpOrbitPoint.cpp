// RammpOrbitPoint.cpp

#include "RammpOrbitPoint.h"

#include "Components/SceneComponent.h"
#include "EngineUtils.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "GameFramework/Actor.h"
#include "RammsUserSettings.h"
#include "UObject/UnrealType.h"

DEFINE_LOG_CATEGORY_STATIC(LogRammpOrbit, Log, All);

namespace RammpOrbitPoint
{
	// OrbitBlueprint's component it orbits around.
	static const FName OrbitPointName(TEXT("OrbitPoint"));

	static TAutoConsoleVariable<float> CVarTurntable(TEXT("ramms.Orbit.Turntable"), 0.0f,
		TEXT("Turn the 3D view around its orbit point by itself, in degrees a second (negative: the other way). 0: as the Turntable setting says."));

	/** The top of Actor's attachment chain: the wheelchair, for the orbit camera in BP_MobileViews. */
	static const AActor* Chair(const AActor* Actor)
	{
		const AActor* Top = Actor;
		while (const AActor* Parent = Top->GetAttachParentActor())
		{
			Top = Parent;
		}
		return Top;
	}
} // namespace RammpOrbitPoint

using namespace RammpOrbitPoint;

// ── URammpOrbitPointComponent ──────────────────────────

URammpOrbitPointComponent::URammpOrbitPointComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
}

bool URammpOrbitPointComponent::IsOrbitCamera(const AActor* Actor)
{
	const FObjectProperty* Property = Actor ? FindFProperty<FObjectProperty>(Actor->GetClass(), OrbitPointName) : nullptr;
	return Property && Property->PropertyClass && Property->PropertyClass->IsChildOf(USceneComponent::StaticClass());
}

void URammpOrbitPointComponent::BeginPlay()
{
	Super::BeginPlay();
	// The baseline is taken at the first tick, not here: a child actor spawned after its parent began
	// play runs BeginPlay before UChildActorComponent attaches it, when its relative location is still
	// a world one.
}

void URammpOrbitPointComponent::Place(float AheadCM) const
{
	USceneComponent* Root = GetOwner() ? GetOwner()->GetRootComponent() : nullptr;
	if (!Root)
	{
		return;
	}
	// The chair's forward direction, level: the orbit point stays at its own height.
	FVector Forward = Chair(GetOwner())->GetActorForwardVector();
	Forward = FVector(Forward.X, Forward.Y, 0.0f).GetSafeNormal(UE_SMALL_NUMBER, Forward);
	FVector Offset = Forward * AheadCM;
	if (const USceneComponent* Parent = Root->GetAttachParent())
	{
		Offset = Parent->GetComponentTransform().InverseTransformVector(Offset);
	}
	const FVector Location = BaseRelativeLocation + Offset;
	if (!Root->GetRelativeLocation().Equals(Location, 0.01))
	{
		Root->SetRelativeLocation(Location);
	}
}

void URammpOrbitPointComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	// Negative: behind the chair.
	const float Target = URammsUserSettings::Get()->OrbitPointAheadCM;
	if (!bPlaced)
	{
		// The first frame: attached by now, so the root's relative location is where the point is at 0.
		if (const USceneComponent* Root = GetOwner() ? GetOwner()->GetRootComponent() : nullptr)
		{
			BaseRelativeLocation = Root->GetRelativeLocation();
		}
		// Straight there, rather than gliding out from the chair at start.
		CurrentAheadCM = Target;
		bPlaced = true;
		UE_LOG(LogRammpOrbit, Log, TEXT("Orbit point %.0f cm ahead of %s (negative: behind)"), Target, *GetNameSafe(Chair(GetOwner())));
	}
	else if (!FMath::IsNearlyEqual(CurrentAheadCM, Target, 0.05f))
	{
		CurrentAheadCM = FMath::FInterpTo(CurrentAheadCM, Target, DeltaTime, EaseSpeed);
		if (FMath::IsNearlyEqual(CurrentAheadCM, Target, 0.05f))
		{
			CurrentAheadCM = Target;
		}
	}
	// Every frame, not only while easing: the chair may turn under a parent that doesn't.
	Place(CurrentAheadCM);

	const float Rate = GetTurntableRate();
	if (Rate != 0.0f)
	{
		Turn(Rate * DeltaTime);
	}
}

float URammpOrbitPointComponent::GetTurntableRate()
{
	const float Override = CVarTurntable.GetValueOnGameThread();
	if (Override != 0.0f)
	{
		return Override;
	}
	const URammsUserSettings* Settings = URammsUserSettings::Get();
	return Settings->bTurntable ? Settings->TurntableDegreesPerSecond : 0.0f;
}

void URammpOrbitPointComponent::Turn(float Degrees)
{
	// The whole rig turns about its root, which is where the orbit point is (the Blueprint resets its
	// OrbitPoint to the root): the camera keeps its own yaw, pitch and distance relative to it, so the
	// view goes round the point. The root's own yaw, about its up axis.
	USceneComponent* Root = GetOwner() ? GetOwner()->GetRootComponent() : nullptr;
	if (!Root)
	{
		return;
	}
	Root->AddLocalRotation(FRotator(0.0f, Degrees, 0.0f));
	if (!bTurnLogged)
	{
		bTurnLogged = true;
		UE_LOG(LogRammpOrbit, Log, TEXT("Turntable: turning %s about its root"), *GetOwner()->GetName());
	}
}

// ── URammpOrbitPointSubsystem ──────────────────────────

bool URammpOrbitPointSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	return World && (World->WorldType == EWorldType::Game || World->WorldType == EWorldType::PIE) && Super::ShouldCreateSubsystem(Outer);
}

void URammpOrbitPointSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	for (TActorIterator<AActor> It(&InWorld); It; ++It)
	{
		Adapt(*It);
	}
	SpawnedHandle = InWorld.AddOnActorSpawnedHandler(FOnActorSpawned::FDelegate::CreateUObject(this, &URammpOrbitPointSubsystem::Adapt));
}

void URammpOrbitPointSubsystem::Deinitialize()
{
	if (UWorld* World = GetWorld(); World && SpawnedHandle.IsValid())
	{
		World->RemoveOnActorSpawnedHandler(SpawnedHandle);
	}
	SpawnedHandle.Reset();
	Super::Deinitialize();
}

void URammpOrbitPointSubsystem::Adapt(AActor* Actor)
{
	if (!URammpOrbitPointComponent::IsOrbitCamera(Actor) || Actor->FindComponentByClass<URammpOrbitPointComponent>())
	{
		return;
	}
	URammpOrbitPointComponent* Component = NewObject<URammpOrbitPointComponent>(Actor, TEXT("RammpOrbitPoint"));
	Component->RegisterComponent();
	UE_LOG(LogRammpOrbit, Log, TEXT("Orbit point setting connected to %s"), *Actor->GetName());
}
