/**

The MIT License (MIT)

Copyright (c) 2023 - present, Hamburg Port Authority


Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.

**/

#include "CityGMLPreCheck.h"

#include "HAL/FileManager.h"
#include "Serialization/Archive.h"

#include <string>

namespace GenericTwin
{

namespace
{
	constexpr int32 ReadChunkSize = 64 * 1024;
	constexpr size_t MaxTagBufferLen = 64 * 1024;
	constexpr size_t MaxCaptureBufferLen = 4096;

	bool IsAsciiSpace(char Ch)
	{
		return Ch == ' ' || Ch == '\t' || Ch == '\r' || Ch == '\n';
	}

	std::string ExtractLocalName(const std::string &TagContent, size_t StartIdx, size_t &OutNameEnd)
	{
		size_t idx = StartIdx;
		while (idx < TagContent.size() && IsAsciiSpace(TagContent[idx]))
		{
			++idx;
		}

		const size_t nameStart = idx;
		while (idx < TagContent.size() && !IsAsciiSpace(TagContent[idx]) && TagContent[idx] != '/' && TagContent[idx] != '>')
		{
			++idx;
		}
		OutNameEnd = idx;

		const size_t colonPos = TagContent.find(':', nameStart);
		if (colonPos != std::string::npos && colonPos < idx)
		{
			return TagContent.substr(colonPos + 1, idx - (colonPos + 1));
		}

		return TagContent.substr(nameStart, idx - nameStart);
	}

	bool ExtractAttributeValue(const std::string &TagContent, size_t SearchStart, const char *AttrName, std::string &OutValue)
	{
		const size_t attrLen = FCStringAnsi::Strlen(AttrName);
		size_t i = SearchStart;
		const size_t n = TagContent.size();

		while (i < n)
		{
			while (i < n && (IsAsciiSpace(TagContent[i]) || TagContent[i] == '/'))
			{
				++i;
			}
			if (i >= n)
			{
				break;
			}

			const size_t nameStart = i;
			while (i < n && !IsAsciiSpace(TagContent[i]) && TagContent[i] != '=' && TagContent[i] != '/')
			{
				++i;
			}
			const size_t nameEnd = i;

			while (i < n && IsAsciiSpace(TagContent[i]))
			{
				++i;
			}

			if (i >= n || TagContent[i] != '=')
			{
				continue;
			}
			++i; // skip '='

			while (i < n && IsAsciiSpace(TagContent[i]))
			{
				++i;
			}

			if (i >= n || (TagContent[i] != '"' && TagContent[i] != '\''))
			{
				continue;
			}

			const char quote = TagContent[i++];
			const size_t valStart = i;
			while (i < n && TagContent[i] != quote)
			{
				++i;
			}
			const size_t valEnd = i;
			if (i < n)
			{
				++i; // skip closing quote
			}

			// Compare attribute local name (strip optional namespace prefix)
			size_t attrLocalStart = nameStart;
			for (size_t k = nameStart; k < nameEnd; ++k)
			{
				if (TagContent[k] == ':')
				{
					attrLocalStart = k + 1;
				}
			}

			if ((nameEnd - attrLocalStart) == attrLen &&
				FCStringAnsi::Strnicmp(TagContent.c_str() + attrLocalStart, AttrName, static_cast<int32>(attrLen)) == 0)
			{
				OutValue = TagContent.substr(valStart, valEnd - valStart);
				return true;
			}
		}

		return false;
	}

	FString DecodeBasicXmlEntities(const FString &InStr)
	{
		FString result = InStr;
		result.ReplaceInline(TEXT("&amp;"), TEXT("&"));
		result.ReplaceInline(TEXT("&lt;"), TEXT("<"));
		result.ReplaceInline(TEXT("&gt;"), TEXT(">"));
		result.ReplaceInline(TEXT("&quot;"), TEXT("\""));
		result.ReplaceInline(TEXT("&apos;"), TEXT("'"));
		return result;
	}

	bool ParseCornerCoordinates(const FString &Text, FVector &OutCoords)
	{
		TArray<FString> tokens;
		Text.ParseIntoArrayWS(tokens);
		if (tokens.Num() < 2)
		{
			return false;
		}

		const double x = FCString::Atod(*tokens[0]);
		const double y = FCString::Atod(*tokens[1]);
		const double z = tokens.Num() >= 3 ? FCString::Atod(*tokens[2]) : 0.0;
		OutCoords = FVector(x, y, z);
		return true;
	}
}

FCityGMLPreCheckResult FCityGMLPreCheck::InspectFile(const FString &AbsoluteFilePath)
{
	FCityGMLPreCheckResult result;

	if (AbsoluteFilePath.IsEmpty())
	{
		result.ErrorMessage = TEXT("No CityGML file path provided.");
		return result;
	}

	if (!IFileManager::Get().FileExists(*AbsoluteFilePath))
	{
		result.ErrorMessage = FString::Printf(TEXT("File not found: %s"), *AbsoluteFilePath);
		return result;
	}

	TUniquePtr<FArchive> reader(IFileManager::Get().CreateFileReader(*AbsoluteFilePath));
	if (!reader)
	{
		result.ErrorMessage = FString::Printf(TEXT("Could not open file: %s"), *AbsoluteFilePath);
		return result;
	}

	const int64 totalSize = reader->TotalSize();
	if (totalSize <= 0)
	{
		result.ErrorMessage = FString::Printf(TEXT("File is empty: %s"), *AbsoluteFilePath);
		return result;
	}

	enum class EScanState : uint8
	{
		Text,
		TagStart,
		TagBody,
		BangStart,
		Comment,
		CData,
		ProcessingInstruction,
		Doctype
	};

	enum class ECaptureMode : uint8
	{
		None,
		Theme,
		LowerCorner,
		UpperCorner
	};

	EScanState state = EScanState::Text;
	ECaptureMode captureMode = ECaptureMode::None;

	char activeQuote = 0;
	int32 envelopeDepth = 0;
	int32 appearanceDepth = 0;
	int32 dashCount = 0;
	int32 bracketCount = 0;
	bool prevWasQuestion = false;
	bool bSawAnyTag = false;
	bool bSawCityModel = false;

	std::string bangPrefix;
	std::string tagBuffer;
	tagBuffer.reserve(256);

	std::string captureBuffer;
	captureBuffer.reserve(256);

	FString envelopeSRS;
	FString fallbackSRS;
	bool bHasLowerCorner = false;
	bool bHasUpperCorner = false;
	FVector lowerCorner = FVector::ZeroVector;
	FVector upperCorner = FVector::ZeroVector;
	TSet<FString> uniqueThemes;

	auto processTag = [&]()
	{
		if (tagBuffer.empty())
		{
			return;
		}

		bSawAnyTag = true;

		if (tagBuffer[0] == '/')
		{
			size_t nameEnd = 0;
			const std::string localName = ExtractLocalName(tagBuffer, 1, nameEnd);

			if (captureMode == ECaptureMode::Theme && localName == "theme")
			{
				FString theme = DecodeBasicXmlEntities(FString(UTF8_TO_TCHAR(captureBuffer.c_str()))).TrimStartAndEnd();
				if (!theme.IsEmpty())
				{
					uniqueThemes.Add(theme);
				}
				captureBuffer.clear();
				captureMode = ECaptureMode::None;
			}
			else if (captureMode == ECaptureMode::LowerCorner && localName == "lowerCorner")
			{
				const FString text = FString(UTF8_TO_TCHAR(captureBuffer.c_str())).TrimStartAndEnd();
				bHasLowerCorner = ParseCornerCoordinates(text, lowerCorner);
				captureBuffer.clear();
				captureMode = ECaptureMode::None;
			}
			else if (captureMode == ECaptureMode::UpperCorner && localName == "upperCorner")
			{
				const FString text = FString(UTF8_TO_TCHAR(captureBuffer.c_str())).TrimStartAndEnd();
				bHasUpperCorner = ParseCornerCoordinates(text, upperCorner);
				captureBuffer.clear();
				captureMode = ECaptureMode::None;
			}

			if (localName == "Envelope" && envelopeDepth > 0)
			{
				--envelopeDepth;
			}
			else if (localName == "Appearance" && appearanceDepth > 0)
			{
				--appearanceDepth;
			}
		}
		else
		{
			// Check for self-closing tag "/>"
			bool bSelfClosing = false;
			size_t checkIdx = tagBuffer.size();
			while (checkIdx > 0 && IsAsciiSpace(tagBuffer[checkIdx - 1]))
			{
				--checkIdx;
			}
			if (checkIdx > 0 && tagBuffer[checkIdx - 1] == '/')
			{
				bSelfClosing = true;
			}

			size_t nameEnd = 0;
			const std::string localName = ExtractLocalName(tagBuffer, 0, nameEnd);

			if (localName == "CityModel")
			{
				bSawCityModel = true;
			}

			if (localName == "Envelope")
			{
				if (envelopeSRS.IsEmpty())
				{
					std::string srsVal;
					if (ExtractAttributeValue(tagBuffer, nameEnd, "srsName", srsVal))
					{
						envelopeSRS = DecodeBasicXmlEntities(FString(UTF8_TO_TCHAR(srsVal.c_str()))).TrimStartAndEnd();
					}
				}

				if (!bSelfClosing)
				{
					++envelopeDepth;
				}
			}
			else if (envelopeSRS.IsEmpty() && fallbackSRS.IsEmpty() && tagBuffer.find("srsName") != std::string::npos)
			{
				std::string srsVal;
				if (ExtractAttributeValue(tagBuffer, nameEnd, "srsName", srsVal))
				{
					fallbackSRS = DecodeBasicXmlEntities(FString(UTF8_TO_TCHAR(srsVal.c_str()))).TrimStartAndEnd();
				}
			}

			if (localName == "Appearance")
			{
				if (!bSelfClosing)
				{
					++appearanceDepth;
				}
			}
			else if (appearanceDepth > 0 && localName == "theme" && !bSelfClosing)
			{
				captureBuffer.clear();
				captureMode = ECaptureMode::Theme;
			}
			else if (envelopeDepth > 0 && !bHasLowerCorner && localName == "lowerCorner" && !bSelfClosing)
			{
				captureBuffer.clear();
				captureMode = ECaptureMode::LowerCorner;
			}
			else if (envelopeDepth > 0 && !bHasUpperCorner && localName == "upperCorner" && !bSelfClosing)
			{
				captureBuffer.clear();
				captureMode = ECaptureMode::UpperCorner;
			}
		}

		tagBuffer.clear();
	};

	TArray<uint8> chunk;
	chunk.SetNumUninitialized(ReadChunkSize);

	int64 bytesRemaining = totalSize;
	while (bytesRemaining > 0)
	{
		const int64 toRead = FMath::Min<int64>(bytesRemaining, ReadChunkSize);
		reader->Serialize(chunk.GetData(), toRead);
		if (reader->IsError())
		{
			result.ErrorMessage = FString::Printf(TEXT("Error reading file: %s"), *AbsoluteFilePath);
			return result;
		}
		bytesRemaining -= toRead;

		const char *data = reinterpret_cast<const char*>(chunk.GetData());
		for (int64 i = 0; i < toRead; ++i)
		{
			const char ch = data[i];

			switch (state)
			{
				case EScanState::Text:
					if (ch == '<')
					{
						state = EScanState::TagStart;
					}
					else if (captureMode != ECaptureMode::None && captureBuffer.size() < MaxCaptureBufferLen)
					{
						captureBuffer.push_back(ch);
					}
					break;

				case EScanState::TagStart:
					if (ch == '!')
					{
						bangPrefix.clear();
						state = EScanState::BangStart;
					}
					else if (ch == '?')
					{
						prevWasQuestion = false;
						state = EScanState::ProcessingInstruction;
					}
					else if (ch == '>')
					{
						state = EScanState::Text;
					}
					else
					{
						tagBuffer.clear();
						tagBuffer.push_back(ch);
						activeQuote = 0;
						state = EScanState::TagBody;
					}
					break;

				case EScanState::BangStart:
					bangPrefix.push_back(ch);
					if (bangPrefix == "--")
					{
						dashCount = 0;
						state = EScanState::Comment;
					}
					else if (bangPrefix == "[CDATA[")
					{
						bracketCount = 0;
						state = EScanState::CData;
					}
					else if (ch == '>')
					{
						state = EScanState::Text;
					}
					else if (bangPrefix.size() >= 7)
					{
						state = EScanState::Doctype;
					}
					break;

				case EScanState::Comment:
					if (ch == '-')
					{
						++dashCount;
					}
					else if (ch == '>' && dashCount >= 2)
					{
						state = EScanState::Text;
						dashCount = 0;
					}
					else
					{
						dashCount = 0;
					}
					break;

				case EScanState::CData:
					if (ch == ']')
					{
						++bracketCount;
					}
					else if (ch == '>' && bracketCount >= 2)
					{
						// Remove trailing "]]" if captured
						if (captureMode != ECaptureMode::None && captureBuffer.size() >= 2)
						{
							captureBuffer.resize(captureBuffer.size() - 2);
						}
						state = EScanState::Text;
						bracketCount = 0;
					}
					else
					{
						bracketCount = 0;
					}

					if (state == EScanState::CData && captureMode != ECaptureMode::None && captureBuffer.size() < MaxCaptureBufferLen)
					{
						captureBuffer.push_back(ch);
					}
					break;

				case EScanState::ProcessingInstruction:
					if (ch == '>' && prevWasQuestion)
					{
						state = EScanState::Text;
					}
					prevWasQuestion = (ch == '?');
					break;

				case EScanState::Doctype:
					if (ch == '>')
					{
						state = EScanState::Text;
					}
					break;

				case EScanState::TagBody:
					if (activeQuote != 0)
					{
						if (ch == activeQuote)
						{
							activeQuote = 0;
						}
						if (tagBuffer.size() < MaxTagBufferLen)
						{
							tagBuffer.push_back(ch);
						}
					}
					else
					{
						if (ch == '"' || ch == '\'')
						{
							activeQuote = ch;
							if (tagBuffer.size() < MaxTagBufferLen)
							{
								tagBuffer.push_back(ch);
							}
						}
						else if (ch == '>')
						{
							processTag();
							state = EScanState::Text;
						}
						else
						{
							if (tagBuffer.size() < MaxTagBufferLen)
							{
								tagBuffer.push_back(ch);
							}
						}
					}
					break;
			}
		}
	}

	if (!bSawAnyTag)
	{
		result.ErrorMessage = FString::Printf(TEXT("File does not appear to be a valid XML/CityGML document: %s"), *AbsoluteFilePath);
		return result;
	}

	if (!bSawCityModel)
	{
		result.ErrorMessage = FString::Printf(TEXT("File does not contain a CityGML CityModel element: %s"), *AbsoluteFilePath);
		return result;
	}

	result.bSuccess = true;
	result.DetectedSRS = !envelopeSRS.IsEmpty() ? envelopeSRS : fallbackSRS;
	result.RecommendedTransformer = DetermineRecommendedTransformer(result.DetectedSRS, bHasLowerCorner || bHasUpperCorner, lowerCorner, upperCorner);

	result.AvailableThemes = uniqueThemes.Array();
	result.AvailableThemes.Sort();

	return result;
}

FString FCityGMLPreCheck::DetermineRecommendedTransformer(const FString &SRSName, bool bHasBounds, const FVector &LowerCorner, const FVector &UpperCorner)
{
	if (!SRSName.IsEmpty())
	{
		const FString upperSRS = SRSName.ToUpper();

		// Check projected CRS indicators first (e.g. "WGS84 / UTM zone 32N" contains both WGS84 and UTM)
		const TArray<FString> projectedHints = {
			TEXT("UTM"),
			TEXT("GK"),
			TEXT("GAUSS"),
			TEXT("MERCATOR"),
			TEXT("LAMBERT"),
			TEXT("PROJECTED"),
			TEXT("DHDN"),
			TEXT("2582"),
			TEXT("2583"),
			TEXT("326"),
			TEXT("327"),
			TEXT("3146"),
			TEXT("3857"),
			TEXT("28992"),
			TEXT("2056"),
			TEXT("2154"),
			TEXT("27700")
		};

		for (const FString &hint : projectedHints)
		{
			if (upperSRS.Contains(hint))
			{
				return TEXT("Default");
			}
		}

		// Check geographic (Lat/Lon) CRS indicators
		const TArray<FString> geographicHints = {
			TEXT("4326"),
			TEXT("4979"),
			TEXT("4258"),
			TEXT("4269"),
			TEXT("CRS84"),
			TEXT("CRS:84"),
			TEXT("WGS84"),
			TEXT("WGS 84"),
			TEXT("WGS_84"),
			TEXT("LONLAT"),
			TEXT("LATLON"),
			TEXT("GEOGRAPHIC")
		};

		for (const FString &hint : geographicHints)
		{
			if (upperSRS.Contains(hint))
			{
				return TEXT("LatLonTransformer");
			}
		}
	}

	// Fallback heuristic using envelope bounds if SRS was missing or unrecognized
	if (bHasBounds)
	{
		auto looksGeographic = [](const FVector &Pt)
		{
			const double ax = FMath::Abs(Pt.X);
			const double ay = FMath::Abs(Pt.Y);
			return (ax <= 180.0 && ay <= 90.0) || (ax <= 90.0 && ay <= 180.0);
		};

		const bool bNonZero = (!LowerCorner.IsNearlyZero() || !UpperCorner.IsNearlyZero());
		if (bNonZero && looksGeographic(LowerCorner) && looksGeographic(UpperCorner))
		{
			return TEXT("LatLonTransformer");
		}
	}

	return TEXT("Default");
}

} // namespace GenericTwin
