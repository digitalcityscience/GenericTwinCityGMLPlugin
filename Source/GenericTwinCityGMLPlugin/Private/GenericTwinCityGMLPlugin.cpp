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

#include "GenericTwinCityGMLPlugin.h"

#include "Layers/LayerRepository.h"

#include "StaticCityGMLLayer.h"
#include "StreamingCityGMLLayer.h"

#include "Transformers/CityGMLCoordinateTransformerFactory.h"
#include "Transformers/DefaultCityGMLCoordinateTransform.h"
#include "Transformers/LatLonCityGMLCoordinateTransformer.h"

#define LOCTEXT_NAMESPACE "FGenericTwinCityGMLPluginModule"

void FGenericTwinCityGMLPluginModule::StartupModule()
{
	LayerRepository::GetInstance().RegisterLayer(UStaticCityGMLLayer::GetLayerMetaData(), &UStaticCityGMLLayer::Create, &UStaticCityGMLLayer::GetDefaultConfiguration, &UStaticCityGMLLayer::GetCreationConfiguration);
	LayerRepository::GetInstance().RegisterLayer(UStreamingCityGMLLayer::GetLayerMetaData(), &UStreamingCityGMLLayer::Create, &UStreamingCityGMLLayer::GetDefaultConfiguration);

	GenericTwin::CityGMLCoordinateTransformerFactory::GetInstance().SetDefaultTransformer(&GenericTwin::DefaultCityGMLCoordinateTransform::Create);
	GenericTwin::CityGMLCoordinateTransformerFactory::GetInstance().RegisterTransformer(TEXT("LatLonTransformer"), &GenericTwin::LatLonCityGMLCoordinateTransformer::Create);

}

void FGenericTwinCityGMLPluginModule::ShutdownModule()
{
}

#undef LOCTEXT_NAMESPACE
	
IMPLEMENT_MODULE(FGenericTwinCityGMLPluginModule, GenericTwinCityGMLPlugin)