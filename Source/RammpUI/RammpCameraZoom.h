// RammpCameraZoom.h
//
// Connects this project's zoomable cameras to RammsUI's zoom controls (IRammsCameraZoom): the
// zoom button's slider and double-tap-and-drag on the scene.
//
// The cameras are Blueprints that implement BPI_Zoomable (the OrbitCamera template's
// OrbitBlueprint, BP_Zoomable_Camera): GetZoom, SetZoom and ResetZoom, 0 all the way out and 1 all
// the way in. Rather than editing them, URammpCameraZoomSubsystem gives each one a
// URammpCameraZoomComponent when the world starts or the camera spawns, and the component forwards
// to those functions. RammsUI finds it on the view target.
//
// The component also keeps the zoom where the operator put it. OrbitBlueprint eases its zoom AND its
// pan back to the middle 16 s after the last touch (its EaseTimer sets PinchEase). The zoom is now
// held: after the camera's own tick, a zoom the easing moved is put back. The pan still eases back.

#pragma once

#include "Components/ActorComponent.h"
#include "CoreMinimal.h"
#include "RammsCameraZoom.h"
#include "Subsystems/WorldSubsystem.h"
#include "RammpCameraZoom.generated.h"

UCLASS(ClassGroup = (Rammp), meta = (BlueprintSpawnableComponent))
class RAMMPUI_API URammpCameraZoomComponent : public UActorComponent, public IRammsCameraZoom
{
	GENERATED_BODY()

public:
	URammpCameraZoomComponent();

	/** Keep the zoom where it was put when the camera starts easing back (OrbitBlueprint's PinchEase). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rammp|Zoom")
	bool bHoldZoom = true;

	/** Whether Actor has BPI_Zoomable's GetZoom and SetZoom. */
	static bool IsZoomable(const AActor* Actor);

	// ── IRammsCameraZoom ────────────────────────────────
	virtual float GetCameraZoom_Implementation() const override;
	virtual void  SetCameraZoom_Implementation(float Zoom) override;
	virtual void  ResetCameraZoom_Implementation() override;

protected:
	virtual void BeginPlay() override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

private:
	/** The owner's zoom through BPI_Zoomable's GetZoom; false without it. */
	bool ReadZoom(float& OutZoom) const;
	void WriteZoom(float Zoom) const;

	/** The zoom to hold while the camera eases; negative before it is known. */
	float HeldZoom = -1.0f;
};

/** Gives every zoomable camera in a game world its URammpCameraZoomComponent. */
UCLASS()
class RAMMPUI_API URammpCameraZoomSubsystem : public UWorldSubsystem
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
