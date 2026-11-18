/**

The MIT License (MIT)

Copyright (c) 2026 - present, Maik Ernst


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

#pragma once

#include "ICityGMLCoordinateTransform.h"
#include "GeoReferencingSystem.h"

namespace GenericTwin {

class DefaultCityGMLCoordinateTransform	: public GenericTwin::ICityGMLCoordinateTransform
{
public:

	static ICityGMLCoordinateTransformPtr Create(AGeoReferencingSystem &GeoRefSystem);

	DefaultCityGMLCoordinateTransform(AGeoReferencingSystem &GeoRefSystem)
		:	m_GeoRefSystem(GeoRefSystem)
	{
	}

	FVector SetReferencePoint(const FVector &ReferencePoint) override
	{
		m_GeoRefSystem.ProjectedToEngine(ReferencePoint, m_RefPointUE);
		return m_RefPointUE;
	}

	virtual FVector operator() (const FVector &pos) override
	{
		FVector transformed;
		m_GeoRefSystem.ProjectedToEngine(pos, transformed);
		transformed -= m_RefPointUE;
		return transformed;
	}

private:

	AGeoReferencingSystem	&m_GeoRefSystem;
	FVector					m_RefPointUE;
	float					m_HeightOffset = 0.0f;
};

ICityGMLCoordinateTransformPtr DefaultCityGMLCoordinateTransform::Create(AGeoReferencingSystem &GeoRefSystem)
{
	return ICityGMLCoordinateTransformPtr(new DefaultCityGMLCoordinateTransform(GeoRefSystem));
}

}
