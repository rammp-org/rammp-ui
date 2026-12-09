// RammpVirtualViews.h
//
// Connects this project's ready-made views around the chair to RammsUI's view button
// (IRammsVirtualViews, URammsViewControl).
//
// The views are BP_MobileViewsActor's cameras: a child actor of BP_MobileDisplay, tagged
// VirtualCameras, that implements BPI_VirtualCameras (GetCameras, GetActiveCamera,
// SetActiveCameraByName). Each camera is tagged with its name (Proximity_FL, Overhead, Orbit, ...).
// Rather than editing the Blueprint, URammpVirtualViewsSubsystem gives it a
// URammpVirtualViewsComponent when the world starts or it spawns, and the component forwards to
// those functions. It offers the cameras the menu knows a place for (Layout), in Layout's order,
// on the top-down picture of the chair the previous UI's view menu (WBP_VirtualCameras) used, and
// where that menu put each one.

#pragma once

#include "Components/ActorComponent.h"
#include "CoreMinimal.h"
#include "RammsVirtualViews.h"
#include "Subsystems/WorldSubsystem.h"
#include "RammpVirtualViews.generated.h"

UCLASS(ClassGroup = (Rammp), meta = (BlueprintSpawnableComponent))
class RAMMPUI_API URammpVirtualViewsComponent : public UActorComponent, public IRammsVirtualViews
{
	GENERATED_BODY()

public:
	URammpVirtualViewsComponent();

	/** The tag of the actor whose cameras these are. */
	static const FName VirtualCamerasTag;

	/** Whether Actor is tagged VirtualCamerasTag and has BPI_VirtualCameras' functions. */
	static bool IsVirtualCameras(const AActor* Actor);

	/**
	 * The views the menu offers, in its order, where each goes on Diagram (its centre, 0..1 across and
	 * down) and its icon: the cameras GetCameras returns, tagged with one of these Ids.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rammp|Views")
	TArray<FRammsVirtualView> Layout;

	/** The top-down picture of the chair, front at the top. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rammp|Views")
	TSoftObjectPtr<UTexture2D> Diagram;

	// ── IRammsVirtualViews ──────────────────────────────
	virtual TArray<FRammsVirtualView> GetVirtualViews_Implementation() const override;
	virtual FName					  GetActiveVirtualView_Implementation() const override;
	virtual void					  SetActiveVirtualView_Implementation(FName Id) override;
	virtual UTexture2D*				  GetVirtualViewDiagram_Implementation() const override;

private:
	/** The Layout entry Camera is tagged with; INDEX_NONE for none. */
	int32 LayoutIndexOf(const AActor* Camera) const;
};

/** Gives the world's VirtualCameras actor its URammpVirtualViewsComponent. */
UCLASS()
class RAMMPUI_API URammpVirtualViewsSubsystem : public UWorldSubsystem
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
