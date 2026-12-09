// RammpOrbitPoint.h
//
// Moves the 3D view's orbit point out in front of the wheelchair (or behind it), by RammsUI's "Orbit
// point" setting (URammsUserSettings::OrbitPointAheadCM, negative behind), so a drag turns the view
// around what the arm is working on rather than around the chair.
//
// The orbit camera is the OrbitCamera template's OrbitBlueprint, a child actor of BP_MobileViews on
// the wheelchair (BP_MobileDisplay). It orbits its own OrbitPoint component, which it resets to its
// root now and then (ResetPosition), so rather than editing the Blueprint the whole actor is moved:
// URammpOrbitPointSubsystem gives it a URammpOrbitPointComponent when the world starts or it spawns,
// and the component slides the actor's root that far along the chair's forward direction (the
// top of its attachment chain), easing there when the setting changes. The camera keeps its
// distance, pitch and yaw, so the view moves forward with the point.
//
// The component can also turn the view by itself, slowly and steadily, for recordings and demos: by
// RammsUI's "Turntable" setting (URammsUserSettings::bTurntable, at TurntableDegreesPerSecond), or the
// console variable ramms.Orbit.Turntable (degrees a second, negative the other way; not 0 overrides
// the setting), it turns the whole camera rig about its root, the orbit point, every frame. A drag
// turns the view through the Blueprint's drift inertia, which a very slow drag (a pixel a second,
// say) drives in jumps rather than steadily.

#pragma once

#include "Components/ActorComponent.h"
#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "RammpOrbitPoint.generated.h"

UCLASS(ClassGroup = (Rammp), meta = (BlueprintSpawnableComponent))
class RAMMPUI_API URammpOrbitPointComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	URammpOrbitPointComponent();

	/** How quickly the point eases to a new setting (FMath::FInterpTo's speed): about 0.5 s at 6. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rammp|Orbit")
	float EaseSpeed = 6.0f;

	/** How far ahead of the chair the point is now, in cm, negative behind (it eases to the setting). */
	UFUNCTION(BlueprintPure, Category = "Rammp|Orbit")
	float GetCurrentAheadCM() const { return CurrentAheadCM; }

	/** Whether Actor is an orbit camera: it has an OrbitPoint scene component (OrbitBlueprint). */
	static bool IsOrbitCamera(const AActor* Actor);

protected:
	virtual void BeginPlay() override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

private:
	/** Puts the root at its own place plus AheadCM along the chair's forward direction. */
	void Place(float AheadCM) const;

	/** How fast the turntable turns the view now, in degrees a second: the console variable if set, else the setting (0: off). */
	static float GetTurntableRate();

	/** Turn the view by Degrees about the orbit point (the turntable). */
	void Turn(float Degrees);

	bool bTurnLogged = false;

	/** The root's relative location at the first tick (attached by then): where the point is at 0. */
	FVector BaseRelativeLocation = FVector::ZeroVector;

	float CurrentAheadCM = 0.0f;
	bool  bPlaced = false;
};

/** Gives the orbit camera in a game world its URammpOrbitPointComponent. */
UCLASS()
class RAMMPUI_API URammpOrbitPointSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;

private:
	void Adapt(AActor* Actor);

	FDelegateHandle SpawnedHandle;
};
