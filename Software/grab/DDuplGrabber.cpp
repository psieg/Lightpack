/*
* DDGrabber.cpp
*
*	Created on: 21.12.2018
*		Project: Lightpack
*
*	Copyright (c) 2014 Patrick Siegler
*
*	Lightpack a USB content-driving ambient lighting system
*
*	Lightpack is free software: you can redistribute it and/or modify
*	it under the terms of the GNU General Public License as published by
*	the Free Software Foundation, either version 2 of the License, or
*	(at your option) any later version.
*
*	Lightpack is distributed in the hope that it will be useful,
*	but WITHOUT ANY WARRANTY; without even the implied warranty of
*	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.	See the
*	GNU General Public License for more details.
*
*	You should have received a copy of the GNU General Public License
*	along with this program.	If not, see <http://www.gnu.org/licenses/>.
*
*/

#include "DDuplGrabber.hpp"
#include "HdrToneMapping.hpp"
#include "SystemSession.hpp"
#include "debug.h"

#ifdef DDUPL_GRAB_SUPPORT
#include <comdef.h>
#include <dxgi1_2.h>
#include <dxgi1_5.h>
#include <dxgi1_6.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <cwchar>
#include <limits>
#include <memory>
#include <new>
#include <vector>
_COM_SMARTPTR_TYPEDEF(IDXGIFactory1, __uuidof(IDXGIFactory1));
_COM_SMARTPTR_TYPEDEF(IDXGIAdapter1, __uuidof(IDXGIAdapter1));
_COM_SMARTPTR_TYPEDEF(IDXGIOutput, __uuidof(IDXGIOutput));
_COM_SMARTPTR_TYPEDEF(IDXGIOutput1, __uuidof(IDXGIOutput1));
_COM_SMARTPTR_TYPEDEF(IDXGIOutput5, __uuidof(IDXGIOutput5));
_COM_SMARTPTR_TYPEDEF(IDXGIOutput6, __uuidof(IDXGIOutput6));
_COM_SMARTPTR_TYPEDEF(IDXGIOutputDuplication, __uuidof(IDXGIOutputDuplication));
_COM_SMARTPTR_TYPEDEF(IDXGIResource, __uuidof(IDXGIResource));
_COM_SMARTPTR_TYPEDEF(IDXGISurface1, __uuidof(IDXGISurface1));
_COM_SMARTPTR_TYPEDEF(ID3D11Device, __uuidof(ID3D11Device));
_COM_SMARTPTR_TYPEDEF(ID3D11DeviceContext, __uuidof(ID3D11DeviceContext));
_COM_SMARTPTR_TYPEDEF(ID3D11Texture2D, __uuidof(ID3D11Texture2D));
_COM_SMARTPTR_TYPEDEF(ID3D11ShaderResourceView, __uuidof(ID3D11ShaderResourceView));
_COM_SMARTPTR_TYPEDEF(ID3D11ComputeShader, __uuidof(ID3D11ComputeShader));
_COM_SMARTPTR_TYPEDEF(ID3D11UnorderedAccessView, __uuidof(ID3D11UnorderedAccessView));
_COM_SMARTPTR_TYPEDEF(ID3D11SamplerState, __uuidof(ID3D11SamplerState));
_COM_SMARTPTR_TYPEDEF(ID3D11Buffer, __uuidof(ID3D11Buffer));


typedef HRESULT(WINAPI *CreateDXGIFactory1Func)(REFIID riid, _Out_ void **ppFactory);
typedef HRESULT(WINAPI *D3D11CreateDeviceFunc)(
	_In_opt_ IDXGIAdapter* pAdapter,
	D3D_DRIVER_TYPE DriverType,
	HMODULE Software,
	UINT Flags,
	_In_reads_opt_(FeatureLevels) CONST D3D_FEATURE_LEVEL* pFeatureLevels,
	UINT FeatureLevels,
	UINT SDKVersion,
	_Out_opt_ ID3D11Device** ppDevice,
	_Out_opt_ D3D_FEATURE_LEVEL* pFeatureLevel,
	_Out_opt_ ID3D11DeviceContext** ppImmediateContext);

#define ACQUIRE_TIMEOUT_INTERVAL 0 // timing is done via the timer freqency, so we don't wait again
#define THREAD_DESTRUCTION_WAIT_TIMEOUT 1500
#define THREAD_REALLOCATE_WAIT_TIMEOUT 1000
#define SDR_WHITE_REFRESH_INTERVAL_MS 2000

namespace {
	// 0 = /1 (no scaling)
	// 1 = /2
	// 2 = /4
	// 3 = /8 (best value for now)
	// 4+ seems to be counter-productive
	static const uint8_t DownscaleMipLevel = 3;

	struct ScopedFrameRelease
	{
		explicit ScopedFrameRelease(IDXGIOutputDuplication* dup = nullptr)
			: duplication(dup)
		{}

		~ScopedFrameRelease()
		{
			releaseNow();
		}

		void attach(IDXGIOutputDuplication* dup)
		{
			duplication = dup;
		}

		void releaseNow()
		{
			if (duplication) {
				duplication->ReleaseFrame();
				duplication = nullptr;
			}
		}

		IDXGIOutputDuplication* duplication{nullptr};
	};

	struct ScopedSurfaceUnmap
	{
		explicit ScopedSurfaceUnmap(IDXGISurface1* s = nullptr)
			: surface(s)
		{}

		~ScopedSurfaceUnmap()
		{
			unmapNow();
		}

		void attach(IDXGISurface1* s)
		{
			surface = s;
		}

		void release()
		{
			surface = nullptr;
		}

		void unmapNow()
		{
			if (surface) {
				surface->Unmap();
				surface = nullptr;
			}
		}

		IDXGISurface1* surface{nullptr};
	};

	struct SdrWhiteLevelRequest
	{
		DISPLAYCONFIG_DEVICE_INFO_HEADER header;
		ULONG sdrWhiteLevel;
	};

	struct AdvancedColorInfoRequest
	{
		DISPLAYCONFIG_DEVICE_INFO_HEADER header;
		UINT32 value; // bit 0: advancedColorSupported, bit 1: advancedColorEnabled
		INT32 colorEncoding;
		UINT32 bitsPerColorChannel;
	};

	bool tryQueryAdvancedColorEnabled(LUID adapterId, UINT32 targetId, bool& outEnabled)
	{
		static constexpr DISPLAYCONFIG_DEVICE_INFO_TYPE kGetAdvancedColorInfo =
			static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(9); // DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO

		AdvancedColorInfoRequest request = {};
		request.header.type = kGetAdvancedColorInfo;
		request.header.size = sizeof(request);
		request.header.adapterId = adapterId;
		request.header.id = targetId;

		if (DisplayConfigGetDeviceInfo(&request.header) == ERROR_SUCCESS) {
			outEnabled = (request.value & 0x2u) != 0;
			return true;
		}
		return false;
	}

	bool tryQuerySdrWhiteScale(LUID adapterId, UINT32 targetId, float& outScale)
	{
		static constexpr DISPLAYCONFIG_DEVICE_INFO_TYPE kGetSdrWhiteLevel =
			static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(11); // DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL

		SdrWhiteLevelRequest request = {};
		request.header.type = kGetSdrWhiteLevel;
		request.header.size = sizeof(request);
		request.header.adapterId = adapterId;
		request.header.id = targetId;

		if (DisplayConfigGetDeviceInfo(&request.header) == ERROR_SUCCESS && request.sdrWhiteLevel > 0) {
			outScale = Grab::HdrToneMapping::sdrWhiteLevelToScale(request.sdrWhiteLevel);
			return true;
		}
		return false;
	}

	bool resolveDisplayConfigTarget(
		const WCHAR* gdiDeviceName,
		const LUID* expectedAdapterLuid,
		LUID& outAdapterId,
		UINT32& outTargetId,
		float* outWhiteScale = nullptr,
		bool* outHasWhiteScale = nullptr)
	{
		if (outHasWhiteScale)
			*outHasWhiteScale = false;
		if (!gdiDeviceName || gdiDeviceName[0] == L'\0')
			return false;

		UINT32 pathCount = 0;
		UINT32 modeCount = 0;
		std::vector<DISPLAYCONFIG_PATH_INFO> paths;
		std::vector<DISPLAYCONFIG_MODE_INFO> modes;

		LONG status = ERROR_INSUFFICIENT_BUFFER;
		for (int attempt = 0; attempt < 3 && status == ERROR_INSUFFICIENT_BUFFER; ++attempt) {
			if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS)
				return false;
			if (pathCount == 0 || modeCount == 0)
				return false;
			paths.resize(pathCount);
			modes.resize(modeCount);
			status = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount, modes.data(), nullptr);
		}
		if (status != ERROR_SUCCESS)
			return false;

		paths.resize(pathCount);
		bool found = false;
		int bestScore = -1;
		LUID bestAdapterId = {};
		UINT32 bestTargetId = 0;
		float bestWhiteScale = Grab::HdrToneMapping::kDefaultSdrWhiteScale;
		bool bestWhiteScaleOk = false;

		for (const DISPLAYCONFIG_PATH_INFO& path : paths) {
			if (!path.targetInfo.targetAvailable)
				continue;

			DISPLAYCONFIG_SOURCE_DEVICE_NAME sourceName = {};
			sourceName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
			sourceName.header.size = sizeof(sourceName);
			sourceName.header.adapterId = path.sourceInfo.adapterId;
			sourceName.header.id = path.sourceInfo.id;

			if (DisplayConfigGetDeviceInfo(&sourceName.header) != ERROR_SUCCESS
				|| std::wcscmp(sourceName.viewGdiDeviceName, gdiDeviceName) != 0)
			{
				continue;
			}

			const bool adapterMatches = expectedAdapterLuid != nullptr
				&& ((path.sourceInfo.adapterId.LowPart == expectedAdapterLuid->LowPart
					&& path.sourceInfo.adapterId.HighPart == expectedAdapterLuid->HighPart)
				|| (path.targetInfo.adapterId.LowPart == expectedAdapterLuid->LowPart
					&& path.targetInfo.adapterId.HighPart == expectedAdapterLuid->HighPart));
			bool advancedColorEnabled = false;
			tryQueryAdvancedColorEnabled(path.targetInfo.adapterId, path.targetInfo.id, advancedColorEnabled);
			float queriedScale = Grab::HdrToneMapping::kDefaultSdrWhiteScale;
			const bool whiteScaleOk = tryQuerySdrWhiteScale(path.targetInfo.adapterId, path.targetInfo.id, queriedScale);

			const int score = DDuplRecovery::scoreDisplayConfigCandidate(
				{ path.targetInfo.targetAvailable != FALSE, adapterMatches, advancedColorEnabled, whiteScaleOk });
			if (score > bestScore) {
				found = true;
				bestScore = score;
				bestAdapterId = path.targetInfo.adapterId;
				bestTargetId = path.targetInfo.id;
				bestWhiteScale = queriedScale;
				bestWhiteScaleOk = whiteScaleOk;
				if (bestScore == 7)
					break;
			}
		}

		if (!found)
			return false;

		outAdapterId = bestAdapterId;
		outTargetId = bestTargetId;
		if (outWhiteScale && outHasWhiteScale && bestWhiteScaleOk) {
			*outWhiteScale = bestWhiteScale;
			*outHasWhiteScale = true;
		}
		return true;
	}

	bool isOutputHdrColorSpace(IDXGIOutput* output)
	{
		if (!output)
			return true;

		IDXGIOutput6Ptr output6;
		if (SUCCEEDED(output->QueryInterface(__uuidof(IDXGIOutput6), (void**)&output6)) && output6) {
			DXGI_OUTPUT_DESC1 desc1 = {};
			if (SUCCEEDED(output6->GetDesc1(&desc1))) {
				return desc1.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
			}
		}
		// Older Windows 10 builds without IDXGIOutput6 cannot report color space; preserve HDR scaling fallback.
		return true;
	}
}

struct DDuplScreenData
{
	DDuplScreenData(IDXGIOutputPtr _output, IDXGIOutputDuplicationPtr _duplication, ID3D11DevicePtr _device, ID3D11DeviceContextPtr _context)
		: output(_output), duplication(_duplication), device(_device), context(_context)
	{}

	IDXGIOutputPtr output{nullptr};
	IDXGIOutputDuplicationPtr duplication{nullptr};
	ID3D11DevicePtr device{nullptr};
	ID3D11DeviceContextPtr context{nullptr};

	ID3D11Texture2DPtr textureCopy{nullptr};
	IDXGISurface1Ptr mappedSurface{nullptr};
	ID3D11Texture2DPtr scaledTexture{nullptr};
	ID3D11ShaderResourceViewPtr scaledTextureView{nullptr};
	UINT cachedMipWidth{0};
	UINT cachedMipHeight{0};
	DXGI_FORMAT cachedMipFormat{DXGI_FORMAT_UNKNOWN};
	bool cachedCanGenerateMips{false};
	bool mipSupportChecked{false};
	bool hdrScaleFailed{false};
	ID3D11Texture2DPtr hdrScaledTexture{nullptr};
	ID3D11ComputeShaderPtr hdrShader{nullptr};
	ID3D11UnorderedAccessViewPtr hdrOutputView{nullptr};
	ID3D11SamplerStatePtr hdrSampler{nullptr};
	ID3D11BufferPtr hdrConstants{nullptr};
	ID3D11Texture2DPtr hdrTile{nullptr};
	ID3D11ShaderResourceViewPtr hdrTileView{nullptr};

	void resetHdrScale()
	{
		hdrOutputView = nullptr;
		hdrSampler = nullptr;
		hdrConstants = nullptr;
		hdrTileView = nullptr;
		hdrTile = nullptr;
		hdrShader = nullptr;
		hdrScaledTexture = nullptr;
	}

	DXGI_MAPPED_RECT surfaceMap{};
	std::vector<unsigned char> hdrConvertedBuffer;
	bool usesHdrBuffer{false};
	WCHAR deviceName[32]{};
	bool isHdrOutput{true};
	bool hasAdapterLuid{false};
	LUID adapterLuid{};
	bool hasDisplayConfigTarget{false};
	LUID displayAdapterId{};
	UINT32 displayTargetId{0};
	float sdrWhiteScale{Grab::HdrToneMapping::kDefaultSdrWhiteScale};
	ULONGLONG lastSdrWhiteCheckMs{0};
};

namespace {
	// Filter FP16 scRGB before the existing CPU HDR tone mapper. The 16 bilinear
	// samples cover every pixel of an aligned 8x8 block, retaining negative and
	// over-range linear values rather than converting to SDR in the GPU.
	// If DXGI does not expose a shader-readable surface, reuse a 256-row strip
	// instead of allocating another full desktop-sized FP16 texture.
	constexpr UINT HdrTileRows = 256;
	struct HdrScaleConstants { UINT outputY, validRows, outputWidth, padding; };
	const char HdrScaleSource[] = R"hlsl(
Texture2D<float4> Source : register(t0);
SamplerState LinearSampler : register(s0);
RWTexture2D<float4> Target : register(u0);
cbuffer Params : register(b0) { uint outputY; uint validRows; uint outputWidth; uint padding; };
[numthreads(8,8,1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (id.x >= outputWidth || id.y >= validRows) return;
    uint width, height;
    Source.GetDimensions(width, height);
    float2 inverseSize = 1.0 / float2(width, height);
    float2 base = float2(id.xy * 8);
    float4 sum = 0;
    [unroll] for (uint y = 0; y < 4; ++y) {
        [unroll] for (uint x = 0; x < 4; ++x) {
            sum += Source.SampleLevel(LinearSampler, (base + float2(x * 2 + 1, y * 2 + 1)) * inverseSize, 0);
        }
    }
    Target[uint2(id.x, id.y + outputY)] = sum * (1.0 / 16.0);
}
)hlsl";

	bool createHdrShader(DDuplScreenData& data, const D3D11_TEXTURE2D_DESC& desc)
	{
		if (data.device->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0)
			return false;
		UINT support = 0;
		if (FAILED(data.device->CheckFormatSupport(desc.Format, &support))
			|| !(support & D3D11_FORMAT_SUPPORT_SHADER_SAMPLE)
			|| !(support & D3D11_FORMAT_SUPPORT_TYPED_UNORDERED_ACCESS_VIEW))
			return false;
		// Use the Windows-supplied compiler; no additional DLL is shipped.
		HMODULE compiler = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
		if (!compiler) return false;
		auto compile = reinterpret_cast<decltype(&D3DCompile)>(GetProcAddress(compiler, "D3DCompile"));
		ID3DBlob* code = nullptr;
		ID3DBlob* errors = nullptr;
		HRESULT hr = compile ? compile(HdrScaleSource, sizeof(HdrScaleSource)-1, nullptr, nullptr, nullptr,
			"main", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors) : E_FAIL;
		if (SUCCEEDED(hr) && code)
			hr = data.device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &data.hdrShader);
		if (errors) {
			if (FAILED(hr)) qWarning() << "LowVRAM HDR shader compile failed" << static_cast<const char*>(errors->GetBufferPointer());
			errors->Release();
		}
		if (code) code->Release();
		FreeLibrary(compiler);
		if (FAILED(hr) || !data.hdrShader) return false;

		D3D11_TEXTURE2D_DESC target{};
		target.Width = desc.Width / 8;
		target.Height = desc.Height / 8;
		target.MipLevels = target.ArraySize = target.SampleDesc.Count = 1;
		target.Format = desc.Format;
		target.Usage = D3D11_USAGE_DEFAULT;
		target.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
		if (FAILED(data.device->CreateTexture2D(&target, nullptr, &data.hdrScaledTexture))
			|| FAILED(data.device->CreateUnorderedAccessView(data.hdrScaledTexture, nullptr, &data.hdrOutputView)))
			return false;
		D3D11_SAMPLER_DESC sampler{};
		sampler.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
		sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
		sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
		sampler.MaxAnisotropy = 1;
		sampler.MaxLOD = D3D11_FLOAT32_MAX;
		if (FAILED(data.device->CreateSamplerState(&sampler, &data.hdrSampler))) return false;
		D3D11_BUFFER_DESC constants{};
		constants.ByteWidth = sizeof(HdrScaleConstants);
		constants.Usage = D3D11_USAGE_DEFAULT;
		constants.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		return SUCCEEDED(data.device->CreateBuffer(&constants, nullptr, &data.hdrConstants));
	}

	bool tryHdrScale(DDuplScreenData& data, ID3D11Texture2D* source, const D3D11_TEXTURE2D_DESC& desc)
	{
		if (qgetenv("PRISMATIK_LOW_VRAM") == "0" || DownscaleMipLevel != 3
			|| desc.Format != DXGI_FORMAT_R16G16B16A16_FLOAT || desc.SampleDesc.Count != 1
			|| desc.Width < 8 || desc.Height < 8 || desc.Width % 8 || desc.Height % 8)
			return false;
		const bool first = !data.hdrShader;
		if (first && !createHdrShader(data, desc)) return false;
		ID3D11ShaderResourceViewPtr input;
		bool direct = (desc.BindFlags & D3D11_BIND_SHADER_RESOURCE)
			&& SUCCEEDED(data.device->CreateShaderResourceView(source, nullptr, &input));
		if (!direct && !data.hdrTile) {
			D3D11_TEXTURE2D_DESC tile{};
			tile.Width = desc.Width;
			tile.Height = (std::min)(HdrTileRows, desc.Height);
			tile.MipLevels = tile.ArraySize = tile.SampleDesc.Count = 1;
			tile.Format = desc.Format;
			tile.Usage = D3D11_USAGE_DEFAULT;
			tile.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			if (FAILED(data.device->CreateTexture2D(&tile, nullptr, &data.hdrTile))
				|| FAILED(data.device->CreateShaderResourceView(data.hdrTile, nullptr, &data.hdrTileView)))
				return false;
		}
		if (direct) {
			data.hdrTileView = nullptr;
			data.hdrTile = nullptr;
		}
		auto* ctx = data.context.GetInterfacePtr();
		auto* srv = direct ? input.GetInterfacePtr() : data.hdrTileView.GetInterfacePtr();
		auto* uav = data.hdrOutputView.GetInterfacePtr();
		auto* sampler = data.hdrSampler.GetInterfacePtr();
		auto* constants = data.hdrConstants.GetInterfacePtr();
		ID3D11ShaderResourceView* nullSrv = nullptr;
		ID3D11UnorderedAccessView* nullUav = nullptr;
		ID3D11SamplerState* nullSampler = nullptr;
		ID3D11Buffer* nullBuffer = nullptr;
		ctx->CSSetShader(data.hdrShader, nullptr, 0);
		ctx->CSSetSamplers(0, 1, &sampler);
		ctx->CSSetConstantBuffers(0, 1, &constants);
		const UINT stride = direct ? desc.Height : HdrTileRows;
		for (UINT y = 0; y < desc.Height; y += stride) {
			const UINT rows = (std::min)(stride, desc.Height-y);
			if (!direct) {
				const D3D11_BOX region{0, y, 0, desc.Width, y+rows, 1};
				ctx->CopySubresourceRegion(data.hdrTile, 0, 0, 0, 0, source, 0, &region);
			}
			const HdrScaleConstants params{y/8, rows/8, desc.Width/8, 0};
			ctx->UpdateSubresource(data.hdrConstants, 0, nullptr, &params, 0, 0);
			ctx->CSSetShaderResources(0, 1, &srv);
			ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
			ctx->Dispatch((params.outputWidth+7)/8, (params.validRows+7)/8, 1);
			// Unbind before the next strip copy and before releasing the DXGI frame.
			ctx->CSSetShaderResources(0, 1, &nullSrv);
			ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, nullptr);
		}
		ctx->CSSetSamplers(0, 1, &nullSampler);
		ctx->CSSetConstantBuffers(0, 1, &nullBuffer);
		ctx->CSSetShader(nullptr, nullptr, 0);
		if (first) qInfo() << "HDR capture: FP16 compute downscaling active:" << (direct ? "direct" : "256-row tiles") << desc.Width << desc.Height;
		return SUCCEEDED(data.device->GetDeviceRemovedReason());
	}

	void refreshSdrWhiteScale(DDuplScreenData& screenData, ULONGLONG nowMs)
	{
		screenData.lastSdrWhiteCheckMs = nowMs;
		const LUID* expectedAdapter = screenData.hasAdapterLuid ? &screenData.adapterLuid : nullptr;

		if (!screenData.hasDisplayConfigTarget) {
			LUID adapterId = {};
			UINT32 targetId = 0;
			float resolvedScale = screenData.sdrWhiteScale;
			bool hasResolvedScale = false;
			if (!resolveDisplayConfigTarget(screenData.deviceName, expectedAdapter, adapterId, targetId, &resolvedScale, &hasResolvedScale))
				return;
			screenData.hasDisplayConfigTarget = true;
			screenData.displayAdapterId = adapterId;
			screenData.displayTargetId = targetId;
			if (hasResolvedScale)
				screenData.sdrWhiteScale = resolvedScale;
			return;
		}

		float queriedScale = screenData.sdrWhiteScale;
		if (tryQuerySdrWhiteScale(screenData.displayAdapterId, screenData.displayTargetId, queriedScale)) {
			screenData.sdrWhiteScale = queriedScale;
			return;
		}

		LUID adapterId = {};
		UINT32 targetId = 0;
		float resolvedScale = screenData.sdrWhiteScale;
		bool hasResolvedScale = false;
		if (!resolveDisplayConfigTarget(screenData.deviceName, expectedAdapter, adapterId, targetId, &resolvedScale, &hasResolvedScale)) {
			screenData.hasDisplayConfigTarget = false;
			return;
		}
		screenData.displayAdapterId = adapterId;
		screenData.displayTargetId = targetId;
		if (hasResolvedScale)
			screenData.sdrWhiteScale = resolvedScale;
	}

	void releaseScreenImageBuffer(GrabbedScreen& screen, DDuplScreenData* screenData)
	{
		if (screenData && screenData->mappedSurface) {
			screenData->mappedSurface->Unmap();
			screenData->mappedSurface = nullptr;
		}
		if (screenData && screenData->usesHdrBuffer) {
			screenData->usesHdrBuffer = false;
		} else if (screenData && screenData->textureCopy) {
			screenData->textureCopy = nullptr;
		} else if (screen.imgData) {
			free((void*)screen.imgData);
		}
		screen.imgData = NULL;
		screen.imgDataSize = 0;
		screen.preserveLastColorWhenEmpty = false;
	}

	void freeScreenList(QList<GrabbedScreen>& screens)
	{
		for (GrabbedScreen& screen : screens)
		{
			DDuplScreenData* screenData = (DDuplScreenData*)screen.associatedData;
			releaseScreenImageBuffer(screen, screenData);

			if (screenData != NULL)
			{
				delete screenData;
				screen.associatedData = NULL;
			}

			screen.scale = 1.0;
			screen.bytesPerRow = 0;
		}

		screens.clear();
	}
}

struct DDuplWorkerState
{
	~DDuplWorkerState()
	{
		// Release screen COM interfaces, adapters, and factory before closing events and unloading DLLs.
		freeScreenList(builtScreens);
		adapters.clear();
		factory = nullptr;

		if (threadEvent)
			CloseHandle(threadEvent);
		if (threadReturnEvent)
			CloseHandle(threadReturnEvent);

		if (dxgiDll)
			FreeLibrary(dxgiDll);
		if (d3d11Dll)
			FreeLibrary(d3d11Dll);
	}

	HANDLE threadEvent{NULL};
	HANDLE threadReturnEvent{NULL};
	HMODULE dxgiDll{NULL};
	HMODULE d3d11Dll{NULL};
	FARPROC createDXGIFactory1Func{NULL};
	FARPROC d3d11CreateDeviceFunc{NULL};
	IDXGIFactory1Ptr factory{nullptr};
	QList<IDXGIAdapter1Ptr> adapters;
	DDuplGrabberThreadCommand command{Exit};
	QList<ScreenInfo> reallocateArg;
	QList<GrabbedScreen> builtScreens;
	bool reallocateResult{false};
	DDuplGrabberState state{Uninitialized};
	ULONGLONG lastRetryCheck{0};
	bool adaptersDirty{false};
	std::atomic<bool> cancelRequested{false};
};

namespace {
	bool recreateAdaptersOnState(DDuplWorkerState& ws)
	{
		if (ws.cancelRequested.load(std::memory_order_acquire))
			return false;

		ws.adapters.clear();
		ws.factory = nullptr;

		if (!ws.createDXGIFactory1Func) {
			ws.adaptersDirty = true;
			return false;
		}

		IDXGIFactory1Ptr factory;
		HRESULT hr = ((CreateDXGIFactory1Func)ws.createDXGIFactory1Func)(__uuidof(IDXGIFactory1), (void**)&factory);
		if (ws.cancelRequested.load(std::memory_order_acquire))
			return false;
		if (FAILED(hr) || !factory)
		{
			qCritical(Q_FUNC_INFO " Failed to CreateDXGIFactory1: 0x%X", hr);
			ws.adaptersDirty = true;
			return false;
		}

		IDXGIAdapter1Ptr adapter;
		HRESULT enumHr = S_OK;
		for (int i = 0; !ws.cancelRequested.load(std::memory_order_acquire) && SUCCEEDED(enumHr = factory->EnumAdapters1(i, &adapter)); i++)
		{
			DXGI_ADAPTER_DESC1 desc;
			if (FAILED(adapter->GetDesc1(&desc)))
				continue;
			if (!ws.cancelRequested.load(std::memory_order_acquire))
				DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Found Adapter: " << QString::fromWCharArray(desc.Description);
			ws.adapters.push_back(adapter);
		}
		if (ws.cancelRequested.load(std::memory_order_acquire)) {
			ws.adapters.clear();
			ws.adaptersDirty = true;
			return false;
		}
		if (enumHr != DXGI_ERROR_NOT_FOUND) {
			qWarning(Q_FUNC_INFO " EnumAdapters1 stopped unexpectedly: 0x%X", enumHr);
		}

		if (ws.adapters.isEmpty()) {
			qWarning(Q_FUNC_INFO " No DXGI adapters enumerated");
			ws.adaptersDirty = true;
			return false;
		}

		ws.factory = factory;
		ws.adaptersDirty = false;
		ws.state = DDuplRecovery::stateAfterAdapterRefresh(ws.state);
		return true;
	}

	bool ensureAdaptersReadyOnState(DDuplWorkerState& ws, QList<GrabbedScreen>* screensToFreeOnFailure)
	{
		const ULONGLONG nowMs = GetTickCount64();
		const bool factoryCurrent = (ws.factory && ws.factory->IsCurrent() == TRUE);
		const auto action = DDuplRecovery::planAdapterEnsure(
			ws.state, ws.adaptersDirty, factoryCurrent, ws.adapters.isEmpty(), nowMs, ws.lastRetryCheck);
		if (action == DDuplRecovery::AdapterEnsureAction::UseExisting) {
			if (ws.state == Uninitialized)
				ws.state = Ready;
			return true;
		}
		if (action == DDuplRecovery::AdapterEnsureAction::DeferBackoff) {
			// Do not call freeScreens() or overwrite ws.lastRetryCheck while waiting for backoff to expire.
			return false;
		}
		if (!recreateAdaptersOnState(ws)) {
			if (screensToFreeOnFailure)
				freeScreenList(*screensToFreeOnFailure);
			if (ws.state != AccessDeniedDesktop && ws.state != AccessDeniedDuplication)
				ws.state = TransientError;
			ws.lastRetryCheck = nowMs;
			return false;
		}
		if (ws.state == Uninitialized)
			ws.state = Ready;
		return true;
	}

	// Must be called from DDuplGrabberThreadProc !
	bool reallocateOnState(DDuplWorkerState& ws, const QList< ScreenInfo > &grabScreens, bool noRecursion = false)
	{
		const auto isCancelled = [&ws]() {
			return ws.cancelRequested.load(std::memory_order_acquire);
		};

		if (isCancelled()) {
			freeScreenList(ws.builtScreens);
			return false;
		}

		if (!ensureAdaptersReadyOnState(ws, &ws.builtScreens))
			return false;

		if (isCancelled()) {
			freeScreenList(ws.builtScreens);
			return false;
		}

		freeScreenList(ws.builtScreens);

		HDESK screensaverDesk = OpenInputDesktop(0, FALSE, DESKTOP_SWITCHDESKTOP);
		if (!screensaverDesk) {
			DWORD err = GetLastError();
			if (isCancelled())
				return false;

			if (err == ERROR_ACCESS_DENIED) {
				// fake success, see grabScreens
				ws.state = AccessDeniedDesktop;
				ws.lastRetryCheck = GetTickCount64();
				qWarning(Q_FUNC_INFO " Access to input desktop denied, retry later");
				return true;
			} else {
				ws.state = TransientError;
				ws.lastRetryCheck = GetTickCount64();
				ws.adaptersDirty = true;
				qCritical(Q_FUNC_INFO " Failed to open input desktop: %x", err);
				return false;
			}
		}

		BOOL success = SetThreadDesktop(screensaverDesk);
		DWORD setDesktopErr = success ? ERROR_SUCCESS : GetLastError();
		CloseDesktop(screensaverDesk);
		if (isCancelled())
			return false;
		if (!success) {
			ws.state = TransientError;
			ws.lastRetryCheck = GetTickCount64();
			qCritical(Q_FUNC_INFO " Failed to set grab desktop: %x", setDesktopErr);
			return false;
		}

		const auto alreadyMatched = [&ws](HMONITOR monitor) {
			for (const GrabbedScreen& built : ws.builtScreens) {
				if (built.screenInfo.handle == monitor)
					return true;
			}
			return false;
		};

		if (!noRecursion && ws.factory && ws.factory->IsCurrent() == FALSE) {
			if (!isCancelled())
				qWarning(Q_FUNC_INFO " DXGI factory is stale. Recreating adapters");
			if (isCancelled() || !recreateAdaptersOnState(ws)) {
				if (!isCancelled()) {
					ws.state = TransientError;
					ws.lastRetryCheck = GetTickCount64();
				}
				return false;
			}
			return reallocateOnState(ws, grabScreens, true);
		}

		for (const IDXGIAdapter1Ptr& adapter : ws.adapters)
		{
			if (isCancelled()) {
				freeScreenList(ws.builtScreens);
				return false;
			}
			if (ws.builtScreens.size() == grabScreens.size())
				break;

			DXGI_ADAPTER_DESC1 adapterDesc = {};
			const bool hasAdapterLuid = SUCCEEDED(adapter->GetDesc1(&adapterDesc));

			ID3D11DevicePtr device;
			ID3D11DeviceContextPtr context;
			IDXGIOutputPtr output;
			HRESULT outHr = S_OK;
			for (int i = 0; !isCancelled() && ws.builtScreens.size() < grabScreens.size() && SUCCEEDED(outHr = adapter->EnumOutputs(i, &output)); i++)
			{
				DXGI_OUTPUT_DESC outputDesc{};
				if (FAILED(output->GetDesc(&outputDesc)))
					continue;

				if (!outputDesc.AttachedToDesktop || outputDesc.Monitor == NULL)
					continue;

				for (const ScreenInfo& screenInfo : grabScreens)
				{
					if (isCancelled()) {
						freeScreenList(ws.builtScreens);
						return false;
					}
					if (screenInfo.handle != outputDesc.Monitor || alreadyMatched(outputDesc.Monitor))
						continue;

					if (!device) {
						D3D_FEATURE_LEVEL featureLevel;
						HRESULT devHr = ((D3D11CreateDeviceFunc)ws.d3d11CreateDeviceFunc)(
							adapter, D3D_DRIVER_TYPE_UNKNOWN, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &device, &featureLevel, &context);
						if (isCancelled()) {
							freeScreenList(ws.builtScreens);
							return false;
						}
						if (FAILED(devHr))
						{
							qCritical(Q_FUNC_INFO " Failed to create D3D11 device: 0x%X", devHr);
							freeScreenList(ws.builtScreens);
							if (!noRecursion && !isCancelled() && recreateAdaptersOnState(ws))
								return reallocateOnState(ws, grabScreens, true);
							if (!isCancelled()) {
								ws.state = TransientError;
								ws.lastRetryCheck = GetTickCount64();
							}
							return false;
						}
					}

					IDXGIOutput1Ptr output1;
					HRESULT hr = output->QueryInterface(IID_IDXGIOutput1, (void**)&output1);
					if (FAILED(hr))
					{
						if (!isCancelled())
							qCritical(Q_FUNC_INFO " Failed to cast output to IDXGIOutput1: 0x%X", hr);
						freeScreenList(ws.builtScreens);
						if (!noRecursion && !isCancelled() && recreateAdaptersOnState(ws))
							return reallocateOnState(ws, grabScreens, true);
						if (!isCancelled()) {
							ws.state = TransientError;
							ws.lastRetryCheck = GetTickCount64();
						}
						return false;
					}

					IDXGIOutputDuplicationPtr duplication;
					static const DXGI_FORMAT kSupportedFormats[] = {
						DXGI_FORMAT_R16G16B16A16_FLOAT,
						DXGI_FORMAT_B8G8R8A8_UNORM,
						DXGI_FORMAT_R8G8B8A8_UNORM
					};
					IDXGIOutput5Ptr output5;
					if (SUCCEEDED(output->QueryInterface(__uuidof(IDXGIOutput5), (void**)&output5))) {
						hr = output5->DuplicateOutput1(device, 0, ARRAYSIZE(kSupportedFormats), kSupportedFormats, &duplication);
						if (DDuplRecovery::shouldFallbackFromDuplicateOutput1(hr)) {
							duplication = nullptr;
							if (isCancelled()) {
								freeScreenList(ws.builtScreens);
								return false;
							}
							qWarning(Q_FUNC_INFO " DuplicateOutput1 returned 0x%X, falling back to DuplicateOutput", hr);
							hr = output1->DuplicateOutput(device, &duplication);
						}
					} else {
						hr = output1->DuplicateOutput(device, &duplication);
					}
					if (isCancelled()) {
						freeScreenList(ws.builtScreens);
						return false;
					}
					if (hr == E_ACCESSDENIED)
					{
						// fake success, see grabScreens
						freeScreenList(ws.builtScreens);
						ws.state = AccessDeniedDuplication;
						ws.lastRetryCheck = GetTickCount64();
						qWarning(Q_FUNC_INFO " Desktop Duplication not available, access denied, retry later");
						return true;
					}
					else if (DDuplRecovery::isPermanentDuplicateOutputError(hr))
					{
						freeScreenList(ws.builtScreens);
						ws.state = Unavailable;
						qCritical(Q_FUNC_INFO " Desktop Duplication not supported on this OS/configuration (desktop 0x%p, 0x%X)", screenInfo.handle, hr);
						return false;
					}
					else if (FAILED(hr))
					{
						freeScreenList(ws.builtScreens);
						if (!noRecursion) {
							qWarning(Q_FUNC_INFO " Failed to duplicate output (0x%X). Recreating adapters", hr);
							if (!isCancelled() && recreateAdaptersOnState(ws))
								return reallocateOnState(ws, grabScreens, true);
						} else {
							qCritical(Q_FUNC_INFO " Failed to duplicate output after adapter recreation: 0x%X", hr);
						}
						if (!isCancelled()) {
							ws.state = TransientError;
							ws.lastRetryCheck = GetTickCount64();
						}
						return false;
					}

					GrabbedScreen grabScreen;
					grabScreen.imgData = (unsigned char *)NULL;
					grabScreen.imgFormat = BufferFormatArgb;
					grabScreen.screenInfo = screenInfo;
					grabScreen.scale = 1.0;
					grabScreen.preserveLastColorWhenEmpty = true;
					switch (outputDesc.Rotation) {
					case DXGI_MODE_ROTATION_ROTATE90:
						grabScreen.rotation = 3; // If the screen is rotated 90, in the screen coordinates the image is rotated 270
						break;
					case DXGI_MODE_ROTATION_ROTATE180:
						grabScreen.rotation = 2;
						break;
					case DXGI_MODE_ROTATION_ROTATE270:
						grabScreen.rotation = 1; // If the screen is rotated 270, in the screen coordinates the image is rotated 90
						break;
					default:
						grabScreen.rotation = 0;
					}
					grabScreen.bytesPerRow = 0;
					DDuplScreenData* screenData = new DDuplScreenData(output, duplication, device, context);
					screenData->hasAdapterLuid = hasAdapterLuid;
					screenData->adapterLuid = adapterDesc.AdapterLuid;
					static_assert(sizeof(screenData->deviceName) == sizeof(outputDesc.DeviceName), "DeviceName size mismatch");
					std::memcpy(screenData->deviceName, outputDesc.DeviceName, sizeof(screenData->deviceName));
					screenData->deviceName[ARRAYSIZE(screenData->deviceName) - 1] = L'\0';
					screenData->isHdrOutput = isOutputHdrColorSpace(output.GetInterfacePtr());
					if (screenData->isHdrOutput) {
						refreshSdrWhiteScale(*screenData, GetTickCount64());
					}
					grabScreen.associatedData = screenData;

					ws.builtScreens.append(grabScreen);

					break;
				}
			}
			if (!isCancelled() && FAILED(outHr) && outHr != DXGI_ERROR_NOT_FOUND) {
				qWarning(Q_FUNC_INFO " EnumOutputs stopped unexpectedly: 0x%X", outHr);
			}
		}

		if (isCancelled()) {
			freeScreenList(ws.builtScreens);
			return false;
		}

		if (ws.builtScreens.size() != grabScreens.size()) {
			qWarning() << Q_FUNC_INFO << "Matched" << ws.builtScreens.size() << "of" << grabScreens.size() << "DXGI outputs during reallocation";
			freeScreenList(ws.builtScreens);
			if (!noRecursion && !isCancelled() && recreateAdaptersOnState(ws))
				return reallocateOnState(ws, grabScreens, true);
			if (!isCancelled()) {
				ws.state = TransientError;
				ws.lastRetryCheck = GetTickCount64();
			}
			return false;
		}

		ws.state = Allocated;
		ws.lastRetryCheck = 0;

		return true;
	}
}

DWORD WINAPI DDuplGrabberThreadProc(LPVOID arg) {
	std::unique_ptr<std::shared_ptr<DDuplWorkerState>> argHolder(
		reinterpret_cast<std::shared_ptr<DDuplWorkerState>*>(arg));
	std::shared_ptr<DDuplWorkerState> state = *argHolder;
	argHolder.reset();

	// Ensure DuplicateOutput1 sees a Per-Monitor DPI aware thread on mixed-DPI setups.
	if (HMODULE user32 = GetModuleHandleW(L"user32.dll")) {
		typedef HANDLE(WINAPI *SetThreadDpiAwarenessContextFunc)(HANDLE);
		if (auto setDpi = reinterpret_cast<SetThreadDpiAwarenessContextFunc>(
			GetProcAddress(user32, "SetThreadDpiAwarenessContext")))
		{
			if (!setDpi(reinterpret_cast<HANDLE>(static_cast<INT_PTR>(-4)))) {
				setDpi(reinterpret_cast<HANDLE>(static_cast<INT_PTR>(-3)));
			}
		}
	}

	while (!state->cancelRequested.load(std::memory_order_acquire)) {
		if (WAIT_OBJECT_0 != WaitForSingleObject(state->threadEvent, INFINITE))
			break;
		if (state->cancelRequested.load(std::memory_order_acquire)) {
			SetEvent(state->threadReturnEvent);
			return 0;
		}
		switch (state->command) {
		case Exit:
			SetEvent(state->threadReturnEvent);
			return 0;
		case Reallocate:
			state->reallocateResult = reallocateOnState(*state, state->reallocateArg);
			break;
		}
		SetEvent(state->threadReturnEvent);
		if (state->cancelRequested.load(std::memory_order_acquire))
			return 0;
	}
	return 0;
}

DDuplGrabber::DDuplGrabber(QObject * parent, GrabberContext *context)
	: GrabberBase(parent, context),
	m_worker(std::make_shared<DDuplWorkerState>()),
	m_cachedScreensWithWidgets(),
	m_lastEmptyOutputCheck(0),
	m_lastNullMonitorCheck(0),
	m_lastErrorLogMs(0),
	m_dllsInitialized(false),
	m_threadCommandPending(false),
	m_grabbingRequested(false),
	m_hadFrameSinceAlloc(false),
	m_releaseResourcesOnWorkerComplete(false),
	m_pendingDisplayReset(false),
	m_thread(NULL),
	m_isSessionLocked(false)
{
}

DDuplGrabber::~DDuplGrabber()
{
	if (m_thread) {
		m_worker->cancelRequested.store(true, std::memory_order_release);
		SetEvent(m_worker->threadEvent);
		if (WAIT_OBJECT_0 != WaitForSingleObject(m_thread, THREAD_DESTRUCTION_WAIT_TIMEOUT)) {
			qWarning(Q_FUNC_INFO " detaching stuck worker thread via shared state on shutdown");
		}
		CloseHandle(m_thread);
		m_thread = NULL;
	}

	// Release GUI-owned screen COM objects while m_worker still keeps dxgi.dll/d3d11.dll loaded.
	freeScreens();
	m_worker.reset();
}

bool DDuplGrabber::init()
{
	if (m_worker->state == Unavailable)
		return false;

	if (!m_dllsInitialized) {
		const ULONGLONG nowMs = GetTickCount64();
		if (m_worker->state == TransientError && !DDuplRecovery::shouldRetryAllocation(m_worker->state, nowMs, m_worker->lastRetryCheck))
			return false;

#ifndef LOAD_LIBRARY_SEARCH_SYSTEM32
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x00000800
#endif
		if (!m_worker->dxgiDll)
			m_worker->dxgiDll = LoadLibraryExW(L"dxgi.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
		if (!m_worker->d3d11Dll)
			m_worker->d3d11Dll = LoadLibraryExW(L"d3d11.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
		if (!m_worker->dxgiDll || !m_worker->d3d11Dll) {
			m_worker->state = Unavailable;
			m_timer->stop();
			return false;
		}

		m_worker->createDXGIFactory1Func = GetProcAddress(m_worker->dxgiDll, "CreateDXGIFactory1");
		m_worker->d3d11CreateDeviceFunc = GetProcAddress(m_worker->d3d11Dll, "D3D11CreateDevice");
		if (!m_worker->createDXGIFactory1Func || !m_worker->d3d11CreateDeviceFunc) {
			m_worker->state = Unavailable;
			m_timer->stop();
			return false;
		}

		if (NULL == (m_worker->threadEvent = CreateEventW(NULL, FALSE, FALSE, NULL))) {
			qCritical(Q_FUNC_INFO " unable to create threadEvent");
			m_worker->state = TransientError;
			m_worker->lastRetryCheck = nowMs;
			return false;
		}

		if (NULL == (m_worker->threadReturnEvent = CreateEventW(NULL, FALSE, FALSE, NULL))) {
			qCritical(Q_FUNC_INFO " unable to create threadReturnEvent");
			CloseHandle(m_worker->threadEvent);
			m_worker->threadEvent = NULL;
			m_worker->state = TransientError;
			m_worker->lastRetryCheck = nowMs;
			return false;
		}

		auto* threadArg = new std::shared_ptr<DDuplWorkerState>(m_worker);
		if (NULL == (m_thread = CreateThread(NULL, 0, DDuplGrabberThreadProc, threadArg, 0, NULL))) {
			delete threadArg;
			qCritical(Q_FUNC_INFO " unable to create thread");
			CloseHandle(m_worker->threadEvent);
			m_worker->threadEvent = NULL;
			CloseHandle(m_worker->threadReturnEvent);
			m_worker->threadReturnEvent = NULL;
			m_worker->state = TransientError;
			m_worker->lastRetryCheck = nowMs;
			return false;
		}

		m_dllsInitialized = true;
	}

	if (!recreateAdaptersOnState(*m_worker)) {
		m_worker->state = TransientError;
		m_worker->lastRetryCheck = GetTickCount64();
		return false;
	}

	m_worker->state = Ready;
	m_worker->lastRetryCheck = 0;
	return true;
}

bool DDuplGrabber::ensureInitialized()
{
	if (m_worker->state == Unavailable)
		return false;

	if (!m_dllsInitialized)
		return init();

	return ensureAdaptersReadyOnState(*m_worker, &_screensWithWidgets);
}

void DDuplGrabber::releaseWorkerAdaptersIfIdle()
{
	freeScreenList(m_worker->builtScreens);
	m_worker->adapters.clear();
	m_worker->factory = nullptr;
	m_worker->adaptersDirty = true;
	if (m_worker->state == Allocated)
		m_worker->state = Ready;
}

void DDuplGrabber::handlePostAllocError(bool isAccessLostOrInvalidCall)
{
	const ULONGLONG nowMs = GetTickCount64();
	const auto transition = DDuplRecovery::transitionAfterGrabError(
		isAccessLostOrInvalidCall, m_hadFrameSinceAlloc, nowMs);
	m_hadFrameSinceAlloc = false;
	m_worker->state = transition.nextState;
	m_worker->adaptersDirty = transition.adaptersDirty;
	m_worker->lastRetryCheck = transition.nextLastRetryCheckMs;
}

void DDuplGrabber::commitWorkerReallocateResult()
{
	m_hadFrameSinceAlloc = false;
	if (m_releaseResourcesOnWorkerComplete && !m_grabbingRequested) {
		m_releaseResourcesOnWorkerComplete = false;
		m_pendingDisplayReset.store(false);
		freeScreens();
		releaseWorkerAdaptersIfIdle();
		return;
	}

	freeScreens();
	_screensWithWidgets.swap(m_worker->builtScreens);

	if (m_worker->state == Unavailable) {
		m_timer->stop();
	}

	if (m_pendingDisplayReset.exchange(false)) {
		if (m_worker->state != Unavailable) {
			m_worker->lastRetryCheck = 0;
			m_lastEmptyOutputCheck = 0;
			m_lastNullMonitorCheck = 0;
			m_lastErrorLogMs = 0;
			m_worker->adaptersDirty = true;
			if (m_worker->state == Allocated || m_worker->state == TransientError || m_worker->state == AccessDeniedDesktop || m_worker->state == AccessDeniedDuplication)
				m_worker->state = LostAccess;
		}
	}
}

bool DDuplGrabber::pollPendingThreadCommand()
{
	if (!m_threadCommandPending)
		return false;

	if (WAIT_OBJECT_0 == WaitForSingleObject(m_worker->threadReturnEvent, 0)) {
		m_threadCommandPending = false;
		commitWorkerReallocateResult();
		return false;
	}
	return true;
}

bool DDuplGrabber::runThreadCommand(DWORD timeout) {
	DWORD errorcode;
	const DDuplGrabberThreadCommand command = m_worker->command;
	ResetEvent(m_worker->threadReturnEvent);
	m_threadCommandPending = true;
	SetEvent(m_worker->threadEvent);

	if (WAIT_OBJECT_0 == (errorcode = WaitForSingleObject(m_worker->threadReturnEvent, timeout))) {
		m_threadCommandPending = false;
		return true;
	}
	else {
		qWarning(Q_FUNC_INFO " couldn't execute thread command: %x %x", command, errorcode);
		return false;
	}
}

void DDuplGrabber::startGrabbing()
{
	// Poll before mutating lifecycle flags so a completed pre-stop worker command still runs deferred cleanup.
	const bool commandPending = pollPendingThreadCommand();
	m_grabbingRequested = true;
	m_releaseResourcesOnWorkerComplete = false;
	m_lastErrorLogMs = 0;
	if (commandPending) {
		m_pendingDisplayReset.store(true);
		GrabberBase::startGrabbing();
	} else {
		m_worker->lastRetryCheck = 0;
		m_lastEmptyOutputCheck = 0;
		m_lastNullMonitorCheck = 0;
		if (m_worker->state == TransientError || m_worker->state == AccessDeniedDesktop || m_worker->state == AccessDeniedDuplication) {
			m_worker->state = LostAccess;
			m_worker->adaptersDirty = true;
		}
		if (m_worker->state != Unavailable)
			GrabberBase::startGrabbing();
	}
}

void DDuplGrabber::stopGrabbing()
{
	m_grabbingRequested = false;
	GrabberBase::stopGrabbing();
	m_hadFrameSinceAlloc = false;
	m_cachedScreensWithWidgets.clear();
	freeScreens();
	if (!pollPendingThreadCommand()) {
		releaseWorkerAdaptersIfIdle();
	} else {
		m_releaseResourcesOnWorkerComplete = true;
	}
}

bool DDuplGrabber::isGrabbingStarted() const
{
	return m_grabbingRequested || GrabberBase::isGrabbingStarted();
}

bool anyWidgetOnThisMonitor(HMONITOR monitor, const QList<GrabWidget *> &grabWidgets)
{
	for (GrabWidget* widget : grabWidgets)
	{
		HMONITOR widgetMonitor = MonitorFromWindow(reinterpret_cast<HWND>(widget->winId()), MONITOR_DEFAULTTONULL);
		if (widgetMonitor == monitor)
		{
			return true;
		}
	}

	return false;
}

QList< ScreenInfo > * DDuplGrabber::screensWithWidgets(QList< ScreenInfo > * result, const QList<GrabWidget *> &grabWidgets)
{
	return __screensWithWidgets(result, grabWidgets);
}

QList< ScreenInfo > * DDuplGrabber::__screensWithWidgets(QList< ScreenInfo > * result, const QList<GrabWidget *> &grabWidgets, bool noRecursion)
{
	result->clear();

	if (pollPendingThreadCommand()) {
		*result = m_cachedScreensWithWidgets;
		return result;
	}

	if (m_worker->state == Unavailable) {
		if (m_timer->isActive())
			m_timer->stop();
		return result;
	}

	if (!ensureInitialized())
		return result;

	bool sawNullMonitor = false;
	for (const IDXGIAdapter1Ptr& adapter : m_worker->adapters)
	{
		IDXGIOutputPtr output;
		HRESULT outHr = S_OK;
		for (int i = 0; SUCCEEDED(outHr = adapter->EnumOutputs(i, &output)); i++)
		{
			DXGI_OUTPUT_DESC outputDesc;
			if (FAILED(output->GetDesc(&outputDesc)))
				continue;

			if (!outputDesc.AttachedToDesktop)
				continue;

			if (outputDesc.Monitor == NULL) {
				sawNullMonitor = true;
				DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Skipping attached monitor with NULL handle";
				continue;
			}

			if (anyWidgetOnThisMonitor(outputDesc.Monitor, grabWidgets))
			{
				bool alreadyAdded = false;
				for (const ScreenInfo& existing : *result) {
					if (existing.handle == outputDesc.Monitor) {
						alreadyAdded = true;
						break;
					}
				}
				if (!alreadyAdded) {
					ScreenInfo screenInfo;
					screenInfo.rect = QRect(
						outputDesc.DesktopCoordinates.left,
						outputDesc.DesktopCoordinates.top,
						outputDesc.DesktopCoordinates.right - outputDesc.DesktopCoordinates.left,
						outputDesc.DesktopCoordinates.bottom - outputDesc.DesktopCoordinates.top);
					screenInfo.handle = outputDesc.Monitor;

					result->append(screenInfo);
				}
			}
		}
		if (outHr != DXGI_ERROR_NOT_FOUND) {
			qWarning(Q_FUNC_INFO " EnumOutputs stopped unexpectedly: 0x%X", outHr);
		}
	}

	const ULONGLONG nowMs = GetTickCount64();
	if (DDuplRecovery::shouldRefreshForNullMonitor(
		m_worker->state, sawNullMonitor, !result->isEmpty(), noRecursion, nowMs, m_worker->lastRetryCheck, m_lastNullMonitorCheck))
	{
		m_lastNullMonitorCheck = nowMs;
		qWarning() << Q_FUNC_INFO << "Found an attached monitor with NULL handle requiring adapter refresh; recreating adapters";
		if (recreateAdaptersOnState(*m_worker))
			return __screensWithWidgets(result, grabWidgets, true);
		freeScreens();
		m_worker->state = TransientError;
		m_worker->lastRetryCheck = nowMs;
		result->clear();
		return result;
	}

	if (DDuplRecovery::shouldRefreshForEmptyOutputs(
		m_worker->state, !result->isEmpty(), !grabWidgets.isEmpty(), noRecursion, nowMs, m_worker->lastRetryCheck, m_lastEmptyOutputCheck))
	{
		m_lastEmptyOutputCheck = nowMs;
		qWarning() << Q_FUNC_INFO << "No matching DXGI outputs found for widgets; recreating adapters";
		if (recreateAdaptersOnState(*m_worker))
			return __screensWithWidgets(result, grabWidgets, true);
		freeScreens();
		m_worker->state = TransientError;
		m_worker->lastRetryCheck = nowMs;
		return result;
	}

	m_cachedScreensWithWidgets = *result;
	return result;
}

void DDuplGrabber::onSessionChange(SystemSession::Status change)
{
	if (change == SystemSession::Status::Locking)
	{
		m_isSessionLocked = true;
	}
	else if (change == SystemSession::Status::Unlocking)
	{
		m_isSessionLocked = false;
	}

	if (DDuplRecovery::shouldResetRecoveryBackoffOnSession(change))
	{
		if (pollPendingThreadCommand()) {
			m_pendingDisplayReset.store(true);
		} else if (m_worker->state != Unavailable) {
			m_worker->lastRetryCheck = 0;
			m_lastEmptyOutputCheck = 0;
			m_lastNullMonitorCheck = 0;
			m_lastErrorLogMs = 0;
			m_worker->adaptersDirty = true;
			if (m_worker->state == TransientError || m_worker->state == AccessDeniedDesktop || m_worker->state == AccessDeniedDuplication)
				m_worker->state = LostAccess;
		}
	}
}

void DDuplGrabber::onDisplayChange()
{
	if (pollPendingThreadCommand()) {
		m_pendingDisplayReset.store(true);
		return;
	}

	if (m_worker->state == Unavailable)
		return;

	DEBUG_LOW_LEVEL << Q_FUNC_INFO << "display change detected, invalidating DXGI adapters";
	m_worker->lastRetryCheck = 0;
	m_lastEmptyOutputCheck = 0;
	m_lastNullMonitorCheck = 0;
	m_lastErrorLogMs = 0;
	m_worker->adaptersDirty = true;
	if (m_worker->state == Allocated || m_worker->state == TransientError || m_worker->state == AccessDeniedDesktop || m_worker->state == AccessDeniedDuplication)
		m_worker->state = LostAccess;
}

bool DDuplGrabber::isReallocationNeeded(const QList< ScreenInfo > &grabScreens) const
{
	if (m_threadCommandPending)
		return false;

	if (m_worker->state != Allocated)
	{
		return DDuplRecovery::shouldRetryAllocation(m_worker->state, GetTickCount64(), m_worker->lastRetryCheck);
	}

	if (m_worker->adaptersDirty || !m_worker->factory || !m_worker->factory->IsCurrent())
		return true;

	if (GrabberBase::isReallocationNeeded(grabScreens))
		return true;

	for (int i = 0; i < grabScreens.size(); ++i) {
		if (grabScreens[i].handle != _screensWithWidgets[i].screenInfo.handle)
			return true;
	}

	return false;
}

void DDuplGrabber::freeScreens()
{
	freeScreenList(_screensWithWidgets);
}

bool DDuplGrabber::reallocate(const QList< ScreenInfo > &grabScreens)
{
	if (pollPendingThreadCommand()) {
		qWarning(Q_FUNC_INFO " previous worker command still running, deferring reallocation");
		return false;
	}

	if (!ensureInitialized())
		return false;

	// Release old GUI-owned screen resources before waking the worker so neither thread shares COM objects.
	freeScreens();

	// Reallocate on the dedicated thread to be able to SetThreadDesktop to the currently active input desktop
	// once the duplication is created, it seems like it can be used from the normal thread.
	m_worker->command = Reallocate;
	m_worker->reallocateArg = grabScreens;
	m_worker->reallocateResult = false;
	freeScreenList(m_worker->builtScreens);
	if (runThreadCommand(THREAD_REALLOCATE_WAIT_TIMEOUT)) {
		commitWorkerReallocateResult();
		return m_worker->reallocateResult;
	}

	// Worker timed out and is still running reallocateOnState(): do NOT touch m_worker->state,
	// adapters, or builtScreens here while the worker owns them; return false until it completes.
	return false;
}

BufferFormat mapDXGIFormatToBufferFormat(DXGI_FORMAT format)
{
	switch (format)
	{
		case DXGI_FORMAT_B8G8R8A8_UNORM:
		case DXGI_FORMAT_B8G8R8A8_TYPELESS:
			return BufferFormatArgb;
		case DXGI_FORMAT_R8G8B8A8_UINT:
		case DXGI_FORMAT_R8G8B8A8_UNORM:
		case DXGI_FORMAT_R8G8B8A8_TYPELESS:
			return BufferFormatAbgr;
		default:
			return BufferFormatUnknown;
	}
}

GrabResult DDuplGrabber::returnBlackBuffer()
{
	DEBUG_HIGH_LEVEL << Q_FUNC_INFO;
	for (GrabbedScreen& screen : _screensWithWidgets)
	{
		DDuplScreenData* screenData = (DDuplScreenData*)screen.associatedData;
		if (screenData && (screenData->usesHdrBuffer || screenData->textureCopy)) {
			// if we have a texture or HDR staging buffer, release ownership before allocating black buffer
			releaseScreenImageBuffer(screen, screenData);
		}
		const DDuplRecovery::BlackBufferLayout layout = DDuplRecovery::calculateBlackBufferLayout(
			screen.screenInfo.rect.width(),
			screen.screenInfo.rect.height(),
			DownscaleMipLevel,
			screen.rotation);
		const size_t sizeNeeded = layout.totalBytes;
		screen.preserveLastColorWhenEmpty = false;
		if (sizeNeeded == 0) {
			const ULONGLONG nowMs = GetTickCount64();
			if (DDuplRecovery::shouldRetryCooldown(nowMs, m_lastErrorLogMs, DDuplRecovery::kTransientErrorRetryMs)) {
				m_lastErrorLogMs = nowMs;
				qCritical(Q_FUNC_INFO " Black buffer layout overflow for %dx%d",
					screen.screenInfo.rect.width(), screen.screenInfo.rect.height());
			}
			return GrabResultError;
		}
		screen.scale = 1.0 / (1 << DownscaleMipLevel);
		screen.imgFormat = BufferFormatArgb;
		screen.bytesPerRow = layout.bytesPerRow;
		if (screen.imgData == NULL) {
			screen.imgData = (unsigned char*)malloc(sizeNeeded);
		} else if (screen.imgDataSize != sizeNeeded) {
			qWarning(Q_FUNC_INFO " Unexpected buffer size %zu where %zu is expected", screen.imgDataSize, sizeNeeded);
			unsigned char* resized = (unsigned char*)realloc((void*)screen.imgData, sizeNeeded);
			if (!resized) {
				free((void*)screen.imgData);
				screen.imgData = NULL;
				screen.imgDataSize = 0;
				const ULONGLONG nowMs = GetTickCount64();
				if (DDuplRecovery::shouldRetryCooldown(nowMs, m_lastErrorLogMs, DDuplRecovery::kTransientErrorRetryMs)) {
					m_lastErrorLogMs = nowMs;
					qCritical(Q_FUNC_INFO " Failed to reallocate black buffer");
				}
				return GrabResultError;
			}
			screen.imgData = resized;
		}
		if (screen.imgData == NULL) {
			const ULONGLONG nowMs = GetTickCount64();
			if (DDuplRecovery::shouldRetryCooldown(nowMs, m_lastErrorLogMs, DDuplRecovery::kTransientErrorRetryMs)) {
				m_lastErrorLogMs = nowMs;
				qCritical(Q_FUNC_INFO " Failed to allocate black buffer");
			}
			screen.imgDataSize = 0;
			return GrabResultError;
		}

		screen.imgDataSize = sizeNeeded;
		ZeroMemory((void*)screen.imgData, screen.imgDataSize);
	}

	return GrabResultOk;
}

GrabResult DDuplGrabber::grabScreens()
{
	if (pollPendingThreadCommand()) {
		return GrabResultFrameNotReady;
	}

	if (m_worker->state != Allocated)
	{
		if (m_worker->state == AccessDeniedDuplication)
		{
			// If access to Desktop Duplication is denied, as far as we know 3D application is running
			// Return black buffers and retry allocation in isReallocationNeeded
			return returnBlackBuffer();
		}
		else if (m_worker->state == AccessDeniedDesktop)
		{
			// If access to the input desktop is denied, as far as we know a secure desktop is active
			// Retry allocation in isReallocationNeeded
			if (m_isSessionLocked)
			{
				// In case of logon screen, keeping the last image will most closely resemble what we've last seen, so GrabResultFrameNotReady is better
				return GrabResultFrameNotReady;
			}
			else
			{
				// In case of UAC prompt, that will at least be what we'll have before and after the prompt, reducing its visual impact
				return returnBlackBuffer();
			}
		}
		else
		{
			return GrabResultFrameNotReady;
		}
	}

	const auto shouldLogError = [this]() {
		const ULONGLONG nowMs = GetTickCount64();
		if (DDuplRecovery::shouldRetryCooldown(nowMs, m_lastErrorLogMs, DDuplRecovery::kTransientErrorRetryMs)) {
			m_lastErrorLogMs = nowMs;
			return true;
		}
		return false;
	};

	try
	{
		bool anyUpdate = false;
		for (GrabbedScreen& screen : _screensWithWidgets)
		{
			if (screen.associatedData == NULL)
			{
				handlePostAllocError(false);
				return GrabResultError;
			}

			DDuplScreenData* screenData = (DDuplScreenData*)screen.associatedData;
			ScopedFrameRelease frameGuard;
			DXGI_OUTDUPL_FRAME_INFO frameInfo;
			IDXGIResourcePtr resource;
			HRESULT hr = screenData->duplication->AcquireNextFrame(ACQUIRE_TIMEOUT_INTERVAL, &frameInfo, &resource);
			if (hr == DXGI_ERROR_WAIT_TIMEOUT)
			{
				// Keep the last image for this screen (or wait for its first frame)
				// without starving updates on sibling monitors.
				continue;
			}
			else if (hr == DXGI_ERROR_ACCESS_LOST || hr == DXGI_ERROR_INVALID_CALL)
			{
				// in theory, DXGI_ERROR_INVALID_CALL is returned if the frame was not released
				// it also happens in conjunction with secure desktop (even though the frame was properly released)
				handlePostAllocError(true);
				DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Lost Access to desktop" << screen.screenInfo.handle << ":" << IntToPtr(0xffffffff & hr) << ", requesting realloc";
				return GrabResultFrameNotReady;
			}
			else if (FAILED(hr))
			{
				handlePostAllocError(false);
				if (shouldLogError())
					qCritical(Q_FUNC_INFO " Failed to AcquireNextFrame: 0x%X", hr);
				return GrabResultError;
			}

			frameGuard.attach(screenData->duplication.GetInterfacePtr());

			if (frameInfo.LastPresentTime.QuadPart == 0) {
				// No update since last aquisition. Consider it done.
				resource = nullptr;
				frameGuard.releaseNow();
				continue;
			}
			ID3D11Texture2DPtr texture;
			hr = resource->QueryInterface(IID_ID3D11Texture2D, (void**)&texture);
			if (FAILED(hr))
			{
				handlePostAllocError(false);
				if (shouldLogError())
					qCritical(Q_FUNC_INFO " Failed to cast resource to ID3D11Texture2D: 0x%X", hr);
				return GrabResultError;
			}

			D3D11_TEXTURE2D_DESC desc;
			texture->GetDesc(&desc);

			// Expect matching or flipped rotation
			if ((screen.rotation % 2 == 0 && (desc.Width != screen.screenInfo.rect.width() || desc.Height != screen.screenInfo.rect.height()))
				|| (screen.rotation % 2 == 1 && (desc.Height != screen.screenInfo.rect.width() || desc.Width != screen.screenInfo.rect.height())))
			{
				handlePostAllocError(false);
				if (shouldLogError()) {
					qCritical(Q_FUNC_INFO " Dimension mismatch: screen %d x %d, texture %d x %d",
						screen.screenInfo.rect.width(),
						screen.screenInfo.rect.height(),
						desc.Width,
						desc.Height);
				}
				return GrabResultError;
			}
			const bool isHdrFp16 = (desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT);
			BufferFormat bufferFormat = isHdrFp16 ? BufferFormatArgb : mapDXGIFormatToBufferFormat(desc.Format);
			if (bufferFormat == BufferFormat::BufferFormatUnknown) {
				qWarning() << "Unsupported format " << desc.Format << " on frame " << grabScreensCount;
				texture = nullptr;
				resource = nullptr;
				frameGuard.releaseNow();
				// This is not a good format. Drop it.
				continue;
			}
			anyUpdate = true;

			if (desc.Width != screenData->cachedMipWidth
				|| desc.Height != screenData->cachedMipHeight
				|| desc.Format != screenData->cachedMipFormat)
			{
				screenData->scaledTextureView = nullptr;
				screenData->scaledTexture = nullptr;
				screenData->cachedCanGenerateMips = false;
				screenData->mipSupportChecked = false;
				screenData->hdrScaleFailed = false;
				screenData->resetHdrScale();
				screenData->cachedMipWidth = desc.Width;
				screenData->cachedMipHeight = desc.Height;
				screenData->cachedMipFormat = desc.Format;
			}

			bool hdrScaled = false;
			if (isHdrFp16 && !screenData->hdrScaleFailed) {
				hdrScaled = tryHdrScale(*screenData, texture.GetInterfacePtr(), desc);
				if (!hdrScaled) {
					screenData->resetHdrScale();
					screenData->hdrScaleFailed = true;
					qInfo() << "HDR capture: using original mipmap downscaling";
				}
			}

			if (!hdrScaled && !screenData->mipSupportChecked) {
				screenData->mipSupportChecked = true;
				UINT fmtSupport = 0;
				const bool canGenerateMips = DownscaleMipLevel > 0
					&& desc.Width >= (1u << DownscaleMipLevel)
					&& desc.Height >= (1u << DownscaleMipLevel)
					&& SUCCEEDED(screenData->device->CheckFormatSupport(desc.Format, &fmtSupport))
					&& (fmtSupport & D3D11_FORMAT_SUPPORT_MIP_AUTOGEN)
					&& (fmtSupport & D3D11_FORMAT_SUPPORT_RENDER_TARGET)
					&& (fmtSupport & D3D11_FORMAT_SUPPORT_TEXTURE2D)
					&& (fmtSupport & D3D11_FORMAT_SUPPORT_SHADER_SAMPLE);

				if (canGenerateMips) {
					D3D11_TEXTURE2D_DESC scaledTextureDesc;
					ZeroMemory(&scaledTextureDesc, sizeof(scaledTextureDesc));
					scaledTextureDesc.Width = desc.Width;
					scaledTextureDesc.Height = desc.Height;
					scaledTextureDesc.MipLevels = DownscaleMipLevel + 1;
					scaledTextureDesc.ArraySize = 1;
					scaledTextureDesc.SampleDesc.Count = 1;
					scaledTextureDesc.SampleDesc.Quality = 0;
					scaledTextureDesc.Usage = D3D11_USAGE_DEFAULT;
					scaledTextureDesc.Format = desc.Format;
					scaledTextureDesc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
					scaledTextureDesc.CPUAccessFlags = 0;
					scaledTextureDesc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;

					hr = screenData->device->CreateTexture2D(&scaledTextureDesc, NULL, &screenData->scaledTexture);
					if (FAILED(hr))
					{
						screenData->scaledTextureView = nullptr;
						screenData->scaledTexture = nullptr;
						screenData->cachedMipFormat = DXGI_FORMAT_UNKNOWN;
						handlePostAllocError(false);
						if (shouldLogError())
							qCritical(Q_FUNC_INFO " Failed to CreateTexture2D: 0x%X", hr);
						return GrabResultError;
					}
					hr = screenData->device->CreateShaderResourceView(screenData->scaledTexture, NULL, &screenData->scaledTextureView);
					if (FAILED(hr))
					{
						screenData->scaledTextureView = nullptr;
						screenData->scaledTexture = nullptr;
						screenData->cachedMipFormat = DXGI_FORMAT_UNKNOWN;
						handlePostAllocError(false);
						if (shouldLogError())
							qCritical(Q_FUNC_INFO " Failed to CreateShaderResourceView: 0x%X", hr);
						return GrabResultError;
					}
					screenData->cachedCanGenerateMips = true;
				}
			}
			const uint8_t effectiveMipLevel = (hdrScaled || screenData->cachedCanGenerateMips) ? DownscaleMipLevel : 0;

			D3D11_TEXTURE2D_DESC texDesc;
			ZeroMemory(&texDesc, sizeof(texDesc));
			texDesc.Width = (std::max)(1u, desc.Width >> effectiveMipLevel);
			texDesc.Height = (std::max)(1u, desc.Height >> effectiveMipLevel);
			texDesc.MipLevels = 1;
			texDesc.ArraySize = 1;
			texDesc.SampleDesc.Count = 1;
			texDesc.SampleDesc.Quality = 0;
			texDesc.Usage = D3D11_USAGE_STAGING;
			texDesc.Format = desc.Format;
			texDesc.BindFlags = 0;
			texDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			texDesc.MiscFlags = 0;

			const size_t maxSize = (std::numeric_limits<size_t>::max)();
			if (static_cast<size_t>(texDesc.Width) > maxSize / 4u) {
				handlePostAllocError(false);
				if (shouldLogError())
					qCritical(Q_FUNC_INFO " Staging buffer width overflow: %u", texDesc.Width);
				return GrabResultError;
			}
			const size_t dstPitch = static_cast<size_t>(texDesc.Width) * 4u;
			if (static_cast<size_t>(texDesc.Height) > maxSize / dstPitch) {
				handlePostAllocError(false);
				if (shouldLogError())
					qCritical(Q_FUNC_INFO " Staging buffer size overflow: %u x %u", texDesc.Width, texDesc.Height);
				return GrabResultError;
			}

			// reset texture and data before getting new one
			releaseScreenImageBuffer(screen, screenData);

			// Allocate HDR destination buffer before Map() so allocation failure never leaks a mapped surface.
			if (isHdrFp16) {
				screenData->hdrConvertedBuffer.resize(static_cast<size_t>(texDesc.Height) * dstPitch);
			}

			hr = screenData->device->CreateTexture2D(&texDesc, NULL, &screenData->textureCopy);
			if (FAILED(hr))
			{
				handlePostAllocError(false);
				if (shouldLogError())
					qCritical(Q_FUNC_INFO " Failed to CreateTexture2D: 0x%X", hr);
				return GrabResultError;
			}

			if (hdrScaled) {
				screenData->context->CopyResource(screenData->textureCopy, screenData->hdrScaledTexture);
			} else if (effectiveMipLevel > 0) {
				screenData->context->CopySubresourceRegion(screenData->scaledTexture, 0, 0, 0, 0, texture, 0, NULL);
				screenData->context->GenerateMips(screenData->scaledTextureView);

				screenData->context->CopySubresourceRegion(screenData->textureCopy, 0, 0, 0, 0, screenData->scaledTexture, effectiveMipLevel, NULL);
			}
			else
				screenData->context->CopyResource(screenData->textureCopy, texture);

			IDXGISurface1Ptr surface;
			hr = screenData->textureCopy->QueryInterface(IID_IDXGISurface1, (void**)&surface);
			if (FAILED(hr))
			{
				screenData->textureCopy = nullptr;
				handlePostAllocError(false);
				if (shouldLogError())
					qCritical(Q_FUNC_INFO " Failed to cast textureCopy to IID_IDXGISurface1: 0x%X", hr);
				return GrabResultError;
			}

			hr = surface->Map(&screenData->surfaceMap, DXGI_MAP_READ);
			if (FAILED(hr))
			{
				screenData->textureCopy = nullptr;
				handlePostAllocError(false);
				if (shouldLogError())
					qCritical(Q_FUNC_INFO " Failed to get surface map: 0x%X", hr);
				return GrabResultError;
			}

			ScopedSurfaceUnmap surfaceUnmap(surface.GetInterfacePtr());
			if (screenData->surfaceMap.Pitch <= 0 || screenData->surfaceMap.pBits == nullptr) {
				surfaceUnmap.unmapNow();
				screenData->textureCopy = nullptr;
				handlePostAllocError(false);
				if (shouldLogError()) {
					qCritical(Q_FUNC_INFO " Invalid mapped surface: pitch=%d, pBits=%p",
						screenData->surfaceMap.Pitch,
						screenData->surfaceMap.pBits);
				}
				return GrabResultError;
			}

			const size_t mappedPitch = static_cast<size_t>(screenData->surfaceMap.Pitch);
			if (isHdrFp16) {
				if (screenData->isHdrOutput) {
					const ULONGLONG nowMs = GetTickCount64();
					if (nowMs >= screenData->lastSdrWhiteCheckMs
						&& (nowMs - screenData->lastSdrWhiteCheckMs) >= SDR_WHITE_REFRESH_INTERVAL_MS)
					{
						refreshSdrWhiteScale(*screenData, nowMs);
					}
				}
				const float effectiveWhiteScale = screenData->isHdrOutput
					? screenData->sdrWhiteScale
					: Grab::HdrToneMapping::kDefaultSdrWhiteScale;

				const bool converted = Grab::HdrToneMapping::convertRgba16fToArgb(
					screenData->surfaceMap.pBits,
					mappedPitch,
					texDesc.Width,
					texDesc.Height,
					effectiveWhiteScale,
					screenData->hdrConvertedBuffer.data(),
					dstPitch);
				surfaceUnmap.unmapNow();
				screenData->textureCopy = nullptr;

				if (!converted) {
					handlePostAllocError(false);
					if (shouldLogError())
						qCritical(Q_FUNC_INFO " Failed to tone-map HDR FP16 frame");
					return GrabResultError;
				}

				screenData->usesHdrBuffer = true;
				screen.imgData = screenData->hdrConvertedBuffer.data();
				screen.imgDataSize = screenData->hdrConvertedBuffer.size();
				screen.imgFormat = BufferFormatArgb;
				screen.scale = 1.0 / (1 << effectiveMipLevel);
				screen.bytesPerRow = dstPitch;
				screen.preserveLastColorWhenEmpty = false;
			} else {
				if (mappedPitch < dstPitch || static_cast<size_t>(texDesc.Height) > maxSize / mappedPitch) {
					surfaceUnmap.unmapNow();
					screenData->textureCopy = nullptr;
					handlePostAllocError(false);
					if (shouldLogError()) {
						qCritical(Q_FUNC_INFO " Invalid SDR mapped buffer geometry: pitch=%zu, width=%u, height=%u",
							mappedPitch, texDesc.Width, texDesc.Height);
					}
					return GrabResultError;
				}
				screenData->mappedSurface = surface;
				surfaceUnmap.release();
				screenData->usesHdrBuffer = false;
				screen.imgData = screenData->surfaceMap.pBits;
				screen.imgDataSize = static_cast<size_t>(texDesc.Height) * mappedPitch;
				screen.imgFormat = bufferFormat;
				screen.scale = 1.0 / (1 << effectiveMipLevel);
				screen.bytesPerRow = mappedPitch;
				screen.preserveLastColorWhenEmpty = false;
			}

			texture = nullptr;
			resource = nullptr;
			frameGuard.releaseNow();
		}

		if (!anyUpdate)
			return GrabResultFrameNotReady;
	}
	catch (const std::bad_alloc&)
	{
		handlePostAllocError(false);
		if (shouldLogError())
			qCritical(Q_FUNC_INFO " Out of memory while converting/mapping captured frame");
		return GrabResultError;
	}
	catch (const _com_error& e)
	{
		handlePostAllocError(false);
		if (shouldLogError())
			qCritical(Q_FUNC_INFO " COM Error: 0x%X", e.Error());
		return GrabResultError;
	}

	m_hadFrameSinceAlloc = true;
	m_lastErrorLogMs = 0;
	return GrabResultOk;
}

#endif