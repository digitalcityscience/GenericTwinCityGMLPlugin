/**

The MIT License (MIT)

Copyright (c) 2023 - present, Hamburg Port Authority


Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the “Software”), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED “AS IS”, WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.

**/


#include "StaticCityGMLLayer.h"

#include "GenericTwin.h"
#include "TwinWorldContext.h"
#include "Common/Configuration/ConfigurationJsonBuilder.h"

#include "GenericTwinCityGMLImport.h"
#include "ICityGMLCoordinateTransform.h"

#include "CityGMLBuildingMeshGenerator.h"
#include "CityGMLPreCheck.h"
#include "Transformers/CityGMLCoordinateTransformerFactory.h"

#include "Utils/FilePathUtils.h"

#include "GeoReferencingSystem.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/Paths.h"

#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

#include "Common/JobQueue/GenericTwinJobDispatcher.h"
#include "Actors/GenericTwinCustomMeshActor.h"

const SLayerMetaData& UStaticCityGMLLayer::GetLayerMetaData()
{
	static SLayerMetaData layerMetaData =	{	TEXT("StaticCityGML")
											,	FText::FromString(TEXT("Static City GML"))
											,	FText::FromString(TEXT("Provides static CityGML geometry"))
											,	ELayerContributionType::Visualisation
											,	ELayerCreationType::RuntimeOnce
											};

	return layerMetaData;
}

TSharedPtr<FJsonObject> UStaticCityGMLLayer::GetDefaultConfiguration()
{
	static TSharedPtr<FJsonObject> defaultConfig;

	if(!defaultConfig)
	{
		ConfigurationJsonBuilder jcb;
		jcb.Begin();
		jcb.AddLiteralValue(TEXT("file"), TEXT("string"), TEXT("CityGML File"), false, TEXT("\"\""));
		jcb.AddStringOption(TEXT("coordinate_transformer"), TEXT("Coordinate Transformer"), false, {TEXT("Default"), TEXT("LatLonTransformer")});
		jcb.AddLiteralValue(TEXT("theme"), TEXT("string"), TEXT("Texture Theme"), false, TEXT("\"\""));
		jcb.AddLiteralValue(TEXT("roof_albedo"), TEXT("color"), TEXT("Dachfarbe"), false, TEXT("[0.8,0.3,0.0]"));
		jcb.AddLiteralValue(TEXT("wall_albedo"), TEXT("color"), TEXT("Wandfarbe"), false, TEXT("[0.4,0.4,0.4]"));
		defaultConfig = jcb.Finalize();
	}

	return defaultConfig;
}

namespace
{
	const FString StaticCityGMLNoThemeOption(TEXT("<None>"));

	class FCityGMLPreCheckJob : public GenericTwin::JobBase
	{
	public:

		FCityGMLPreCheckJob(const FString &RawFilePath, const FString &AbsoluteFilePath, LayerRepository::OnCreationConfigCompleteFunc OnComplete)
			: JobBase(GenericTwin::EJobType::Background)
			, m_RawFilePath(RawFilePath)
			, m_AbsoluteFilePath(AbsoluteFilePath)
			, m_OnComplete(MoveTemp(OnComplete))
		{
		}

		virtual GenericTwin::TJobBasePtr Execute() override
		{
			m_Result = GenericTwin::FCityGMLPreCheck::InspectFile(m_AbsoluteFilePath);
			return GenericTwin::TJobBasePtr();
		}

		virtual void OnJobFinished() override
		{
			if (!m_OnComplete)
			{
				return;
			}

			if (!m_Result.bSuccess)
			{
				m_OnComplete(false, m_Result.ErrorMessage, true, TSharedPtr<FJsonObject>());
				return;
			}

			const TArray<FString> transformers = { TEXT("Default"), TEXT("LatLonTransformer") };
			const int32 selectedTransformerIdx = (m_Result.RecommendedTransformer == TEXT("LatLonTransformer")) ? 1 : 0;

			TArray<FString> themes;
			themes.Add(StaticCityGMLNoThemeOption);
			themes.Append(m_Result.AvailableThemes);
			const int32 selectedThemeIdx = themes.Num() > 1 ? 1 : 0;

			const FString displaySRS = m_Result.DetectedSRS.IsEmpty()
				? TEXT("Unknown (not specified in file)")
				: m_Result.DetectedSRS;

			ConfigurationJsonBuilder jcb;
			jcb.Begin();
			jcb.SetStepTitle(TEXT("Import Settings"));
			jcb.AddStringValue(TEXT("file"), TEXT("string"), TEXT("CityGML File"), false, m_RawFilePath, true);
			jcb.AddStringValue(TEXT("detected_srs"), TEXT("string"), TEXT("Coordinate System (SRS)"), false, displaySRS, true);
			jcb.AddStringOption(TEXT("coordinate_transformer"), TEXT("Coordinate Transformer"), false, transformers, selectedTransformerIdx);
			jcb.AddStringOption(TEXT("theme"), TEXT("Texture Theme"), false, themes, selectedThemeIdx);
			jcb.AddLiteralValue(TEXT("roof_albedo"), TEXT("color"), TEXT("Dachfarbe"), false, TEXT("[0.8,0.3,0.0]"));
			jcb.AddLiteralValue(TEXT("wall_albedo"), TEXT("color"), TEXT("Wandfarbe"), false, TEXT("[0.4,0.4,0.4]"));

			TSharedPtr<FJsonObject> stepConfig = jcb.Finalize();
			m_OnComplete(true, FString(), false, stepConfig);
		}

	private:

		FString											m_RawFilePath;
		FString											m_AbsoluteFilePath;
		LayerRepository::OnCreationConfigCompleteFunc	m_OnComplete;
		GenericTwin::FCityGMLPreCheckResult				m_Result;
	};
}

void UStaticCityGMLLayer::GetCreationConfiguration(FTwinWorldContext &TwinWorldCtx, int32 CurrentStep, const TSharedPtr<FJsonObject> &AccumulatedParameters, LayerRepository::OnCreationConfigCompleteFunc OnComplete)
{
	if (!OnComplete)
	{
		return;
	}

	if (CurrentStep == 0)
	{
		FString previousFile;
		if (AccumulatedParameters.IsValid() && AccumulatedParameters->HasTypedField<EJson::String>(TEXT("file")))
		{
			previousFile = AccumulatedParameters->GetStringField(TEXT("file"));
		}

		ConfigurationJsonBuilder jcb;
		jcb.Begin();
		jcb.SetStepTitle(TEXT("Select CityGML File"));
		jcb.AddStringValue(TEXT("file"), TEXT("string"), TEXT("CityGML File"), false, previousFile);
		OnComplete(true, FString(), true, jcb.Finalize());
		return;
	}

	if (CurrentStep == 1)
	{
		FString rawFilePath;
		if (AccumulatedParameters.IsValid() && AccumulatedParameters->HasTypedField<EJson::String>(TEXT("file")))
		{
			rawFilePath = AccumulatedParameters->GetStringField(TEXT("file")).TrimStartAndEnd().TrimChar(TCHAR('"'));
		}

		if (rawFilePath.IsEmpty())
		{
			OnComplete(false, TEXT("Please enter a CityGML file path."), true, TSharedPtr<FJsonObject>());
			return;
		}

		const FString absolutePath = GenericTwin::FPathUtils::MakeAbsolutPath(rawFilePath, FPaths::LaunchDir());
		TSharedPtr<FCityGMLPreCheckJob> preCheckJob(new FCityGMLPreCheckJob(rawFilePath, absolutePath, MoveTemp(OnComplete)));
		FGenericTwinJobDispatcher::DispatchJob(preCheckJob);
		return;
	}

	OnComplete(false, FString::Printf(TEXT("Invalid creation step: %d"), CurrentStep), false, TSharedPtr<FJsonObject>());
}

ULayerBase* UStaticCityGMLLayer::Create(FTwinWorldContext &TwinWorldCtx, const TSharedPtr<FJsonObject> &Parameters)
{
	UStaticCityGMLLayer *layer = NewObject<UStaticCityGMLLayer>(TwinWorldCtx.World, FName(), RF_Standalone);

	if(layer)
	{
		layer->OnConstruction(GetLayerMetaData(), ELayerPriority::Medium);
		layer->extractParameters(*Parameters);
	}

	return layer;
}


UStaticCityGMLLayer::UStaticCityGMLLayer()
{
}

const TSharedPtr<FJsonObject> UStaticCityGMLLayer::GetRuntimeConfiguration() const
{
	const FString jsonFormatStr = FString(TEXT("{\"configuration\":[{\"key\":\"wall_albedo\",\"type\":\"color\",\"display_name\":\"Wandfarbe\",\"is_realtime\":true,\"value\": [{0},{1},{2}]},{\"key\":\"roof_albedo\",\"type\":\"color\",\"display_name\":\"Dachfarbe\",\"is_realtime\":true,\"value\": [{3},{4},{5}]}]}"));
	const FString jsonStr = FString::Format(*jsonFormatStr, {m_WallAlbedo.R, m_WallAlbedo.G, m_WallAlbedo.B, m_RoofAlbedo.R, m_RoofAlbedo.G, m_RoofAlbedo.B });

	TSharedRef<TJsonReader<>> reader = TJsonReaderFactory<>::Create(jsonStr);
	TSharedPtr<FJsonObject> jsonObject;
	FJsonSerializer::Deserialize(reader, jsonObject);

	return jsonObject;
}

void UStaticCityGMLLayer::UpdateConfiguration(TSharedPtr<FJsonObject> UpdatedConfiguration)
{
	if(UpdatedConfiguration->HasTypedField<EJson::Array>(TEXT("wall_albedo")))
	{
		const TArray<TSharedPtr<FJsonValue>> arrayVals = UpdatedConfiguration->GetArrayField(TEXT("wall_albedo"));
		m_WallAlbedo = FLinearColor(arrayVals[0]->AsNumber(), arrayVals[1]->AsNumber(), arrayVals[2]->AsNumber(), 1.0f);
		if(m_WallMaterial)
		{
			m_WallMaterial->SetVectorParameterValue("Albedo", m_WallAlbedo);
		}
	}
	if (UpdatedConfiguration->HasTypedField<EJson::Array>(TEXT("roof_albedo")))
	{
		const TArray<TSharedPtr<FJsonValue>> arrayVals = UpdatedConfiguration->GetArrayField(TEXT("roof_albedo"));
		m_RoofAlbedo = FLinearColor(arrayVals[0]->AsNumber(), arrayVals[1]->AsNumber(), arrayVals[2]->AsNumber(), 1.0f);
		if (m_RoofMaterial)
		{
			m_RoofMaterial->SetVectorParameterValue("Albedo", m_RoofAlbedo);
		}
	}
}

void UStaticCityGMLLayer::extractParameters(const FJsonObject &Parameters)
{
	if(Parameters.HasTypedField<EJson::String>(TEXT("file")))
	{
		m_Files.Add( Parameters.GetStringField("file").TrimStartAndEnd().TrimChar( TCHAR('"')) );
	}
	else if	(	Parameters.HasTypedField<EJson::String>(TEXT("base_path"))
			&&	Parameters.HasTypedField<EJson::String>(TEXT("files"))
			)
	{
		m_BasePath = Parameters.GetStringField("base_path");
		FString files = Parameters.GetStringField("files");
		TArray<FString> parts;
		files.ParseIntoArray(parts, TEXT(","));
		for(const auto &p : parts)
			m_Files.Add( p.TrimStartAndEnd() );
	}

	if(m_Files.IsEmpty() == false)
	{
		if (Parameters.HasTypedField<EJson::String>(TEXT("coordinate_transformer")))
			m_TransformerName = Parameters.GetStringField("coordinate_transformer");

		if (Parameters.HasTypedField<EJson::String>(TEXT("theme")))
		{
			const FString themeValue = Parameters.GetStringField("theme").TrimStartAndEnd();
			m_Theme = (themeValue == StaticCityGMLNoThemeOption) ? FString() : themeValue;
		}


		if (Parameters.HasTypedField<EJson::Array>(TEXT("wall_albedo")))
		{
			const TArray<TSharedPtr<FJsonValue>> arrayVals = Parameters.GetArrayField(TEXT("wall_albedo"));
			m_WallAlbedo = FLinearColor(arrayVals[0]->AsNumber(), arrayVals[1]->AsNumber(), arrayVals[2]->AsNumber(), 1.0f);
		}

		if (Parameters.HasTypedField<EJson::Array>(TEXT("roof_albedo")))
		{
			const TArray<TSharedPtr<FJsonValue>> arrayVals = Parameters.GetArrayField(TEXT("roof_albedo"));
			m_RoofAlbedo = FLinearColor(arrayVals[0]->AsNumber(), arrayVals[1]->AsNumber(), arrayVals[2]->AsNumber(), 1.0f);
		}

		if (Parameters.HasTypedField<EJson::Boolean>(TEXT("disable_caching")))
			m_DisableCaching = Parameters.GetBoolField(TEXT("disable_caching"));

		// const TArray < TSharedPtr < FJsonValue > > *filesArray = 0;
		// if	(	Parameters.TryGetArrayField(TEXT("files"), filesArray)
		// 	&&	filesArray
		// 	)
		// {
		// 	for(const auto &fileVal : (*filesArray))
		// 	{
		// 		m_Files.Add( fileVal->AsString() );
		// 	}
		// }

	}
}

UStaticCityGMLLayer::~UStaticCityGMLLayer()
{
}

void UStaticCityGMLLayer::InitializeLayer(FTwinWorldContext &TwinWorldCtx)
{
	createMaterials(TwinWorldCtx.World);
	m_nextFileToLoad = 0;
	m_isFilePending = false;
}

void UStaticCityGMLLayer::UpdateView(FTwinWorldContext &TwinWorldCtx, float DeltaSeconds)
{
	if	(	!m_isFilePending
		&&	m_nextFileToLoad < m_Files.Num()
		)
	{
		const FString fileName = FPaths::Combine(m_BasePath, m_Files[m_nextFileToLoad]);
		TSharedPtr<LoadModelJob> loadJobPtr(new LoadModelJob(*this, *(TwinWorldCtx.GeoReferencingSystem), GenericTwin::FPathUtils::MakeAbsolutPath(fileName, FPaths::LaunchDir())));

		FGenericTwinJobDispatcher::DispatchJob(loadJobPtr);

		m_isFilePending = true;
	}
}

void UStaticCityGMLLayer::OnVisibilityChanged(FTwinWorldContext& TwinWorldCtx)
{
	for(AActor *actor : m_Actors)
		actor->SetActorHiddenInGame(!m_isVisible);
}

void UStaticCityGMLLayer::OnEndPlay(FTwinWorldContext &TwinWorldCtx)
{
	for(AGenericTwinCustomMeshActor* a : m_Actors)
	{
		a->Release();
	}
}

UStaticCityGMLLayer::LoadModelJob::LoadModelJob(UStaticCityGMLLayer &Layer, AGeoReferencingSystem &GeoReferencingSystem, const FString &FileName)
	:	JobBase(GenericTwin::EJobType::Background)
	,	m_Layer(Layer)
	,	m_GeoReferencingSystem(GeoReferencingSystem)
	,	m_FileName(FileName)
{
}

GenericTwin::TJobBasePtr UStaticCityGMLLayer::LoadModelJob::Execute()
{
	m_MeshGeneratorPtr = TSharedPtr<FCityGMLBuildingMeshGenerator>( new FCityGMLBuildingMeshGenerator(0.2f, FPaths::GetPath(m_FileName), 4096) );
	if(m_MeshGeneratorPtr)
	{
		if	(	m_Layer.m_DisableCaching
			||	m_MeshGeneratorPtr->LoadFromCache(m_FileName, m_LowerLeft) == false
			)
		{
			STATUS_MESSAGE_PERSISTENT(Info, TEXT("Loading CityGML file %s"), *(m_Layer.m_Files[m_Layer.m_nextFileToLoad]));
			TSharedPtr<GenericTwin::ICityGMLImporter> importer = FGenericTwinCityGMLImportModule::GetImporter();
			if	(	importer
				&&	importer->Load(m_FileName)
				)
			{
				STATUS_MESSAGE(Info, TEXT("CityGML file %s loaded"), *(m_Layer.m_Files[m_Layer.m_nextFileToLoad]));
				auto transformerPtr = GenericTwin::CityGMLCoordinateTransformerFactory::GetInstance().CreateTransformer(m_Layer.m_TransformerName, m_GeoReferencingSystem);

				if(transformerPtr.IsValid())
				{
					m_LowerLeft = transformerPtr->SetReferencePoint(importer->GetMinExtent());
					
					STATUS_MESSAGE_PERSISTENT(Info, TEXT("Processing CityGML file ..."));
					TArray<GenericTwin::SCityGMLBuilding> buildings = importer->GetBuildings(*transformerPtr, m_Layer.m_Theme);
					m_MeshGeneratorPtr->Build(buildings, true);
					m_MeshGeneratorPtr->CompressTextures(false);

					if(m_Layer.m_DisableCaching == false)
						m_MeshGeneratorPtr->SaveToCache(m_FileName, m_LowerLeft);

					STATUS_MESSAGE(Info, TEXT("Processing CityGML file finished"));
				}

			}
			else
			{
				STATUS_MESSAGE(Warning, TEXT("Couldn't load CityGML file %s"), *(m_Layer.m_Files[m_Layer.m_nextFileToLoad]));
			}
		}
	}

	return GenericTwin::TJobBasePtr();
}


void UStaticCityGMLLayer::LoadModelJob::OnJobFinished()
{
	AGenericTwinCustomMeshActor* actor = 0;
	
	actor = m_Layer.GetWorld()->SpawnActor<AGenericTwinCustomMeshActor>(FVector::ZeroVector, FRotator::ZeroRotator, FActorSpawnParameters());
	if(actor)
	{
		if(m_MeshGeneratorPtr->GetTexturedMeshSection().IsEmpty() == false)
		{
			UMaterialInstanceDynamic *materialInst = UMaterialInstanceDynamic::Create(m_Layer.m_TexturedBaseMaterial, m_Layer.GetWorld());
			if(materialInst)
			{
				GenericTwin::TextureProxyPtr texProxyPtr = m_MeshGeneratorPtr->GetAtlasTextureArray();
				if	(	texProxyPtr
					&&	texProxyPtr->IsValid()
					)
				{
					FString samplerName(TEXT("TextureAtlasArray"));
					materialInst->SetTextureParameterValue(*samplerName, texProxyPtr->GetTexture2DArray());
					actor->AddTextureProxy(texProxyPtr);
				}
			}
			actor->AddMeshSection(m_MeshGeneratorPtr->GetTexturedMeshSection(), materialInst);
		}

		actor->AddMeshSection(m_MeshGeneratorPtr->GetRoofMeshSection(), m_Layer.m_RoofMaterial);
		actor->AddMeshSection(m_MeshGeneratorPtr->GetWallMeshSection(), m_Layer.m_WallMaterial);

		actor->SetActorHiddenInGame(!m_Layer.m_isVisible);
		actor->SetActorLocation(m_LowerLeft);

		FVector origin;
		FVector extent;
		actor->GetActorBounds(false, origin, extent);
		m_Layer.m_MinExtent = origin - extent;
		m_Layer.m_MaxExtent += origin + extent;

		m_Layer.m_Actors.Add(actor);

		STATUS_MESSAGE(Info, TEXT("CityGML file %s added to scene"), *(m_Layer.m_Files[m_Layer.m_nextFileToLoad]));
	}
	else
	{
		STATUS_MESSAGE(Info, TEXT("Failed to create CityGML - Actor"));
	}

	m_Layer.m_isFilePending = false;
	m_Layer.m_nextFileToLoad++;
}


void UStaticCityGMLLayer::createMaterials(UWorld *World)
{
	UMaterial *texBaseMat = Cast<UMaterial>(StaticLoadObject(UMaterial::StaticClass(), 0, TEXT("/GenericTwinCityGMLPlugin/Materials/M_CityGML_Textured")));
	if(texBaseMat)
	{
		m_TexturedBaseMaterial = texBaseMat;
	}

	UMaterialInstance*roofBaseMat = Cast<UMaterialInstance>(StaticLoadObject(UMaterialInstance::StaticClass(), 0, TEXT("/GenericTwinCityGMLPlugin/Materials/MI_CityGML_Roof")));
	if(roofBaseMat)
	{
		m_RoofMaterial = UMaterialInstanceDynamic::Create(roofBaseMat, World);
		if(m_RoofMaterial)
		{
			m_RoofMaterial->SetVectorParameterValue("Albedo", m_RoofAlbedo);
		}
	}

	UMaterialInstance*wallBaseMat = Cast<UMaterialInstance>(StaticLoadObject(UMaterialInstance::StaticClass(), 0, TEXT("/GenericTwinCityGMLPlugin/Materials/MI_CityGML_Wall")));
	if(wallBaseMat)
	{
		m_WallMaterial = UMaterialInstanceDynamic::Create(wallBaseMat, World);
		if(m_WallMaterial)
		{
			m_WallMaterial->SetVectorParameterValue("Albedo", m_WallAlbedo);
		}
	}
}

bool UStaticCityGMLLayer::GetLayerExtent(FVector &MinExtent, FVector &MaxExtent, GenericTwin::ECoordinateSystem CoordinateSystem) const
{
	switch(CoordinateSystem)
	{
		case GenericTwin::ECoordinateSystem::Unreal:
			MinExtent = m_MinExtent;
			MaxExtent = m_MaxExtent;
			break;

		case GenericTwin::ECoordinateSystem::WGS84:
			{
				AGeoReferencingSystem *geoRefSystem = AGenericTwin::GetInstance()->GetWorldContext().GeoReferencingSystem;
				FGeographicCoordinates geoLocation;
				geoRefSystem->EngineToGeographic(m_MinExtent, geoLocation);
				MinExtent = FVector(geoLocation.Longitude, geoLocation.Latitude, geoLocation.Altitude);
				geoRefSystem->EngineToGeographic(m_MaxExtent, geoLocation);
				MaxExtent = FVector(geoLocation.Longitude, geoLocation.Latitude, geoLocation.Altitude);
			}
			break;

		case GenericTwin::ECoordinateSystem::Projected:
			MinExtent = m_MinExtent;
			MaxExtent = m_MaxExtent;
			break;

	}

	return true;
}
