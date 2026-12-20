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
	/** A fresh asset of type T at PackagePath/AssetName; an older file or object of that name is thrown away. */
	template <typename T>
	inline T* CreateOrReplaceAsset(const FString& PackagePath, const FString& AssetName)
	{
		FString FullPackageName = PackagePath / AssetName;
		FString PackageFileName = FPackageName::LongPackageNameToFilename(FullPackageName, FPackageName::GetAssetPackageExtension());
		if (FPaths::FileExists(PackageFileName))
		{
			IFileManager::Get().Delete(*PackageFileName, false, true);
		}
		UPackage* Package = CreatePackage(*FullPackageName);

		if (UObject* Existing = StaticFindObject(nullptr, Package, *AssetName))
		{
			Existing->Rename(nullptr, GetTransientPackage(), REN_DontCreateRedirectors | REN_NonTransactional);
		}

		T* Asset = NewObject<T>(Package, *AssetName, RF_Public | RF_Standalone | RF_MarkAsRootSet);
		FAssetRegistryModule::AssetCreated(Asset);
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
