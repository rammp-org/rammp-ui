// RammpVirtualViews.cpp

#include "RammpVirtualViews.h"

#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "UObject/ConstructorHelpers.h"
#include "UObject/UnrealType.h"

#define LOCTEXT_NAMESPACE "RammpVirtualViews"

DEFINE_LOG_CATEGORY_STATIC(LogRammpViews, Log, All);

const FName URammpVirtualViewsComponent::VirtualCamerasTag(TEXT("VirtualCameras"));

namespace RammpVirtualViews
{
	// BPI_VirtualCameras' functions, and their parameters.
	static const FName GetCamerasName(TEXT("GetCameras"));
	static const FName GetActiveCameraName(TEXT("GetActiveCamera"));
	static const FName SetActiveCameraByNameName(TEXT("SetActiveCameraByName"));
	static const FName CamerasParam(TEXT("Cameras"));
	static const FName CameraParam(TEXT("Camera"));
	static const FName CameraNameParam(TEXT("CameraName"));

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
	};

	/** Call Owner's parameterless function Name and read its actor output Param. */
	AActor* CallForActor(AActor* Owner, FName Name, FName Param)
	{
		UFunction* Function = Owner ? Owner->FindFunction(Name) : nullptr;
		if (!Function)
		{
			return nullptr;
		}
		FParams Params(Function);
		Owner->ProcessEvent(Function, Params.Buffer.GetData());
		const FObjectProperty* Out = CastField<FObjectProperty>(Function->FindPropertyByName(Param));
		return Out ? Cast<AActor>(Out->GetObjectPropertyValue_InContainer(Params.Buffer.GetData())) : nullptr;
	}

	FRammsVirtualView View(const TCHAR* Id, const FText& Label, double X, double Y, UTexture2D* Icon)
	{
		FRammsVirtualView V;
		V.Id = FName(Id);
		V.Label = Label;
		V.DiagramPosition = FVector2D(X, Y);
		V.Icon = Icon;
		return V;
	}
} // namespace RammpVirtualViews

using namespace RammpVirtualViews;

// ── URammpVirtualViewsComponent ────────────────────────

URammpVirtualViewsComponent::URammpVirtualViewsComponent()
{
	PrimaryComponentTick.bCanEverTick = false;

	static ConstructorHelpers::FObjectFinder<UTexture2D> CameraIcon(TEXT("/Game/UI/Icons/T_camera-outline.T_camera-outline"));
	static ConstructorHelpers::FObjectFinder<UTexture2D> OrbitIcon(TEXT("/Game/UI/Icons/3d_rotation.3d_rotation"));
	UTexture2D* Camera = CameraIcon.Succeeded() ? CameraIcon.Object : nullptr;
	UTexture2D* Orbit = OrbitIcon.Succeeded() ? OrbitIcon.Object : nullptr;

	// Where WBP_VirtualCameras put each camera's button on the 261.5 x 438 picture, as fractions of it.
	Layout = {
		View(TEXT("Proximity_FL"), LOCTEXT("FrontLeft", "Front left"), 0.092, 0.055, Camera),
		View(TEXT("Proximity_Front"), LOCTEXT("Front", "Front"), 0.5, 0.055, Camera),
		View(TEXT("Proximity_FR"), LOCTEXT("FrontRight", "Front right"), 0.908, 0.055, Camera),
		View(TEXT("OverTheShoulder"), LOCTEXT("OverTheShoulder", "Over the shoulder"), 0.5, 0.336, Camera),
		View(TEXT("Overhead"), LOCTEXT("Overhead", "Overhead"), 0.5, 0.5, Camera),
		View(TEXT("Backup"), LOCTEXT("Backup", "Backing up"), 0.5, 0.726, Camera),
		View(TEXT("Proximity_Rear"), LOCTEXT("Rear", "Rear"), 0.5, 0.945, Camera),
		View(TEXT("Orbit"), LOCTEXT("Orbit", "3D orbit"), 0.857, 0.84, Orbit),
	};
	Diagram = TSoftObjectPtr<UTexture2D>(FSoftObjectPath(TEXT("/Game/UI/Images/rammp_v0_top_down.rammp_v0_top_down")));
}

bool URammpVirtualViewsComponent::IsVirtualCameras(const AActor* Actor)
{
	return Actor && Actor->ActorHasTag(VirtualCamerasTag) && Actor->FindFunction(GetCamerasName) && Actor->FindFunction(GetActiveCameraName)
		&& Actor->FindFunction(SetActiveCameraByNameName);
}

int32 URammpVirtualViewsComponent::LayoutIndexOf(const AActor* Camera) const
{
	if (!Camera)
	{
		return INDEX_NONE;
	}
	for (int32 I = 0; I < Layout.Num(); ++I)
	{
		if (Camera->ActorHasTag(Layout[I].Id))
		{
			return I;
		}
	}
	return INDEX_NONE;
}

TArray<FRammsVirtualView> URammpVirtualViewsComponent::GetVirtualViews_Implementation() const
{
	TArray<FRammsVirtualView> Views;
	AActor*					  Owner = GetOwner();
	UFunction*				  Function = Owner ? Owner->FindFunction(GetCamerasName) : nullptr;
	if (!Function)
	{
		return Views;
	}
	FParams Params(Function);
	Owner->ProcessEvent(Function, Params.Buffer.GetData());
	const FArrayProperty* Out = CastField<FArrayProperty>(Function->FindPropertyByName(CamerasParam));
	const FObjectProperty* Inner = Out ? CastField<FObjectProperty>(Out->Inner) : nullptr;
	if (!Inner)
	{
		return Views;
	}
	TArray<bool> Present;
	Present.SetNumZeroed(Layout.Num());
	FScriptArrayHelper Array(Out, Out->ContainerPtrToValuePtr<void>(Params.Buffer.GetData()));
	for (int32 I = 0; I < Array.Num(); ++I)
	{
		const int32 Index = LayoutIndexOf(Cast<AActor>(Inner->GetObjectPropertyValue(Array.GetRawPtr(I))));
		if (Index != INDEX_NONE)
		{
			Present[Index] = true;
		}
	}
	for (int32 I = 0; I < Layout.Num(); ++I)
	{
		if (Present[I])
		{
			Views.Add(Layout[I]);
		}
	}
	return Views;
}

FName URammpVirtualViewsComponent::GetActiveVirtualView_Implementation() const
{
	const int32 Index = LayoutIndexOf(CallForActor(GetOwner(), GetActiveCameraName, CameraParam));
	return Index != INDEX_NONE ? Layout[Index].Id : NAME_None;
}

void URammpVirtualViewsComponent::SetActiveVirtualView_Implementation(FName Id)
{
	AActor*	   Owner = GetOwner();
	UFunction* Function = Owner ? Owner->FindFunction(SetActiveCameraByNameName) : nullptr;
	if (!Function || Id.IsNone())
	{
		return;
	}
	FParams			   Params(Function);
	const FStrProperty* Name = CastField<FStrProperty>(Function->FindPropertyByName(CameraNameParam));
	if (!Name)
	{
		UE_LOG(LogRammpViews, Warning, TEXT("%s's SetActiveCameraByName has no CameraName string"), *Owner->GetName());
		return;
	}
	Name->SetPropertyValue_InContainer(Params.Buffer.GetData(), Id.ToString());
	Owner->ProcessEvent(Function, Params.Buffer.GetData());
}

UTexture2D* URammpVirtualViewsComponent::GetVirtualViewDiagram_Implementation() const
{
	return Diagram.LoadSynchronous();
}

// ── URammpVirtualViewsSubsystem ────────────────────────

bool URammpVirtualViewsSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	return World && (World->WorldType == EWorldType::Game || World->WorldType == EWorldType::PIE) && Super::ShouldCreateSubsystem(Outer);
}

void URammpVirtualViewsSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	for (TActorIterator<AActor> It(&InWorld); It; ++It)
	{
		Adapt(*It);
	}
	SpawnedHandle = InWorld.AddOnActorSpawnedHandler(FOnActorSpawned::FDelegate::CreateUObject(this, &URammpVirtualViewsSubsystem::Adapt));
}

void URammpVirtualViewsSubsystem::Deinitialize()
{
	if (UWorld* World = GetWorld(); World && SpawnedHandle.IsValid())
	{
		World->RemoveOnActorSpawnedHandler(SpawnedHandle);
	}
	SpawnedHandle.Reset();
	Super::Deinitialize();
}

void URammpVirtualViewsSubsystem::Adapt(AActor* Actor)
{
	// A child actor gets its tags from its template as it spawns, before this sees it.
	if (!URammpVirtualViewsComponent::IsVirtualCameras(Actor) || Actor->FindComponentByClass<URammpVirtualViewsComponent>())
	{
		return;
	}
	URammpVirtualViewsComponent* Component = NewObject<URammpVirtualViewsComponent>(Actor, TEXT("RammpVirtualViews"));
	Component->RegisterComponent();
	UE_LOG(LogRammpViews, Log, TEXT("View button connected to %s"), *Actor->GetName());
}

#undef LOCTEXT_NAMESPACE
