#pragma once

#include "AssetRegistry/AssetRegistryModule.h"
#include "HAL/FileManager.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

/** Asset helpers shared by the demo builder commandlet and the spray asset builder. */
namespace SwashDemoHelpers
{
	// One commandlet invocation builds a fresh set in memory. Publish only after validation.
	inline FString AssetRoot;
	inline TArray<UObject*> StagedAssets;

	template <typename T>
	inline T* CreateDemoAsset(const FString& AssetName)
	{
		check(!AssetRoot.IsEmpty());
		const FString PackageName = AssetRoot / AssetName;
		UPackage* Package = CreatePackage(*PackageName);
		T* Asset = NewObject<T>(Package, *AssetName, RF_Public | RF_Standalone | RF_MarkAsRootSet);
		FAssetRegistryModule::AssetCreated(Asset);
		StagedAssets.Add(Asset);
		Package->MarkPackageDirty();
		return Asset;
	}

	inline bool SaveAssetPackage(UObject* Asset)
	{
		if (!Asset)
		{
			return false;
		}
		UPackage* Package = Asset->GetOutermost();
		Package->MarkPackageDirty();
		FString PackageFileName = FPackageName::LongPackageNameToFilename(Package->GetName(), FPackageName::GetAssetPackageExtension());
		if (FPackageName::DoesPackageExist(Package->GetName()) || FPaths::FileExists(PackageFileName))
		{
			UE_LOG(LogTemp, Error, TEXT("Refusing to overwrite %s"), *PackageFileName);
			return false;
		}
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(PackageFileName), true);
		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		SaveArgs.SaveFlags = SAVE_None;
		const bool bSaved = UPackage::SavePackage(Package, Asset, *PackageFileName, SaveArgs);
		if (!bSaved)
		{
			UE_LOG(LogTemp, Error, TEXT("SwashDemoBuilder: FAILED to save asset %s"), *PackageFileName);
		}
		return bSaved;
	}
}
