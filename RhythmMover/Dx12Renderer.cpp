#include "pch.h"
#include "Dx12Renderer.h"
#include "Texture.h"

#include <d3dcompiler.h>

using Microsoft::WRL::ComPtr;

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")

namespace
{
	void ThrowIfFailed(HRESULT hr)
	{
		assert(SUCCEEDED(hr));
	}

	fs::path FindQuadShaderPath()
	{
		wchar_t modulePath[MAX_PATH] = {};
		GetModuleFileNameW(nullptr, modulePath, MAX_PATH);

		fs::path exeDir = fs::path(modulePath).parent_path();
		fs::path projectPath = exeDir.parent_path().parent_path() / L"2025_winapi_framework_22" / L"QuadTexture.hlsl";
		if (fs::exists(projectPath))
			return projectPath;

		fs::path cwdPath = fs::current_path() / L"2025_winapi_framework_22" / L"QuadTexture.hlsl";
		if (fs::exists(cwdPath))
			return cwdPath;

		return L"QuadTexture.hlsl";
	}

	D3D12_RESOURCE_BARRIER Transition(ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
	{
		D3D12_RESOURCE_BARRIER barrier{};
		barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
		barrier.Transition.pResource = resource;
		barrier.Transition.StateBefore = before;
		barrier.Transition.StateAfter = after;
		barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
		return barrier;
	}

	UINT Align(UINT value, UINT alignment)
	{
		return (value + alignment - 1) & ~(alignment - 1);
	}
}

bool Dx12Renderer::Init(HWND hWnd, UINT width, UINT height)
{
	m_width = width;
	m_height = height;

	if (!CreateDeviceObjects(hWnd))
		return false;
	if (!CreatePipeline())
		return false;
	if (!CreateFrameResources())
		return false;

	return true;
}

void Dx12Renderer::Release()
{
	WaitForGpu();

	for (auto& pair : m_textureCache)
		SAFE_DELETE(pair.second);
	m_textureCache.clear();

	for (auto& pair : m_dynamicTextures)
		SAFE_DELETE(pair.second);
	m_dynamicTextures.clear();

	if (m_vertexBuffer && m_mappedVertices)
		m_vertexBuffer->Unmap(0, nullptr);
	m_mappedVertices = nullptr;

	if (m_fenceEvent)
	{
		CloseHandle(m_fenceEvent);
		m_fenceEvent = nullptr;
	}
}

bool Dx12Renderer::CreateDeviceObjects(HWND hWnd)
{
	UINT factoryFlags = 0;
#if defined(_DEBUG)
	ComPtr<ID3D12Debug> debugController;
	if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debugController))))
	{
		debugController->EnableDebugLayer();
		factoryFlags |= DXGI_CREATE_FACTORY_DEBUG;
	}
#endif

	if (FAILED(CreateDXGIFactory2(factoryFlags, IID_PPV_ARGS(&m_factory))))
		return false;

	ComPtr<IDXGIAdapter1> adapter;
	for (UINT i = 0; m_factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i)
	{
		DXGI_ADAPTER_DESC1 desc{};
		adapter->GetDesc1(&desc);
		if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
			continue;
		if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_device))))
			break;
	}

	if (!m_device)
	{
		ComPtr<IDXGIAdapter> warpAdapter;
		if (FAILED(m_factory->EnumWarpAdapter(IID_PPV_ARGS(&warpAdapter))))
			return false;
		if (FAILED(D3D12CreateDevice(warpAdapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_device))))
			return false;
	}

	D3D12_COMMAND_QUEUE_DESC queueDesc{};
	queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
	if (FAILED(m_device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&m_commandQueue))))
		return false;

	DXGI_SWAP_CHAIN_DESC1 swapChainDesc{};
	swapChainDesc.BufferCount = FrameCount;
	swapChainDesc.Width = m_width;
	swapChainDesc.Height = m_height;
	swapChainDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	swapChainDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	swapChainDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
	swapChainDesc.SampleDesc.Count = 1;

	ComPtr<IDXGISwapChain1> swapChain;
	if (FAILED(m_factory->CreateSwapChainForHwnd(m_commandQueue.Get(), hWnd, &swapChainDesc, nullptr, nullptr, &swapChain)))
		return false;
	if (FAILED(m_factory->MakeWindowAssociation(hWnd, DXGI_MWA_NO_ALT_ENTER)))
		return false;
	if (FAILED(swapChain.As(&m_swapChain)))
		return false;

	m_frameIndex = m_swapChain->GetCurrentBackBufferIndex();

	D3D12_DESCRIPTOR_HEAP_DESC rtvHeapDesc{};
	rtvHeapDesc.NumDescriptors = FrameCount;
	rtvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
	if (FAILED(m_device->CreateDescriptorHeap(&rtvHeapDesc, IID_PPV_ARGS(&m_rtvHeap))))
		return false;
	m_rtvDescriptorSize = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

	D3D12_DESCRIPTOR_HEAP_DESC srvHeapDesc{};
	srvHeapDesc.NumDescriptors = MaxSrvCount;
	srvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
	srvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
	if (FAILED(m_device->CreateDescriptorHeap(&srvHeapDesc, IID_PPV_ARGS(&m_srvHeap))))
		return false;
	m_srvDescriptorSize = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

	if (FAILED(m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence))))
		return false;
	m_fenceValues[m_frameIndex] = 1;
	m_fenceEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
	return m_fenceEvent != nullptr;
}

bool Dx12Renderer::CreatePipeline()
{
	ComPtr<ID3DBlob> vertexShader;
	ComPtr<ID3DBlob> pixelShader;
	ComPtr<ID3DBlob> error;

	UINT compileFlags = 0;
#if defined(_DEBUG)
	compileFlags = D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#endif

	fs::path shaderPath = FindQuadShaderPath();
	if (FAILED(D3DCompileFromFile(shaderPath.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, "VSMain", "vs_5_0", compileFlags, 0, &vertexShader, &error)))
		return false;
	if (FAILED(D3DCompileFromFile(shaderPath.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, "PSMain", "ps_5_0", compileFlags, 0, &pixelShader, &error)))
		return false;

	D3D12_DESCRIPTOR_RANGE range{};
	range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
	range.NumDescriptors = 1;
	range.BaseShaderRegister = 0;
	range.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

	D3D12_ROOT_PARAMETER rootParam{};
	rootParam.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
	rootParam.DescriptorTable.NumDescriptorRanges = 1;
	rootParam.DescriptorTable.pDescriptorRanges = &range;
	rootParam.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

	D3D12_STATIC_SAMPLER_DESC sampler{};
	sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
	sampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
	sampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
	sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
	sampler.ShaderRegister = 0;
	sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

	D3D12_ROOT_SIGNATURE_DESC rootSignatureDesc{};
	rootSignatureDesc.NumParameters = 1;
	rootSignatureDesc.pParameters = &rootParam;
	rootSignatureDesc.NumStaticSamplers = 1;
	rootSignatureDesc.pStaticSamplers = &sampler;
	rootSignatureDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

	ComPtr<ID3DBlob> signature;
	if (FAILED(D3D12SerializeRootSignature(&rootSignatureDesc, D3D_ROOT_SIGNATURE_VERSION_1, &signature, &error)))
		return false;
	if (FAILED(m_device->CreateRootSignature(0, signature->GetBufferPointer(), signature->GetBufferSize(), IID_PPV_ARGS(&m_rootSignature))))
		return false;

	D3D12_INPUT_ELEMENT_DESC inputElementDescs[] =
	{
		{ "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
		{ "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
		{ "COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
	};

	D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc{};
	psoDesc.InputLayout = { inputElementDescs, _countof(inputElementDescs) };
	psoDesc.pRootSignature = m_rootSignature.Get();
	psoDesc.VS = { vertexShader->GetBufferPointer(), vertexShader->GetBufferSize() };
	psoDesc.PS = { pixelShader->GetBufferPointer(), pixelShader->GetBufferSize() };
	psoDesc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
	psoDesc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
	psoDesc.RasterizerState.DepthClipEnable = TRUE;
	psoDesc.BlendState.RenderTarget[0].BlendEnable = TRUE;
	psoDesc.BlendState.RenderTarget[0].SrcBlend = D3D12_BLEND_SRC_ALPHA;
	psoDesc.BlendState.RenderTarget[0].DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
	psoDesc.BlendState.RenderTarget[0].BlendOp = D3D12_BLEND_OP_ADD;
	psoDesc.BlendState.RenderTarget[0].SrcBlendAlpha = D3D12_BLEND_ONE;
	psoDesc.BlendState.RenderTarget[0].DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
	psoDesc.BlendState.RenderTarget[0].BlendOpAlpha = D3D12_BLEND_OP_ADD;
	psoDesc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
	psoDesc.SampleMask = UINT_MAX;
	psoDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
	psoDesc.NumRenderTargets = 1;
	psoDesc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
	psoDesc.SampleDesc.Count = 1;

	return SUCCEEDED(m_device->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&m_pipelineState)));
}

bool Dx12Renderer::CreateFrameResources()
{
	D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = m_rtvHeap->GetCPUDescriptorHandleForHeapStart();
	for (UINT i = 0; i < FrameCount; ++i)
	{
		if (FAILED(m_swapChain->GetBuffer(i, IID_PPV_ARGS(&m_renderTargets[i]))))
			return false;
		m_device->CreateRenderTargetView(m_renderTargets[i].Get(), nullptr, rtvHandle);
		rtvHandle.ptr += m_rtvDescriptorSize;

		if (FAILED(m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&m_commandAllocators[i]))))
			return false;
	}

	if (FAILED(m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_commandAllocators[m_frameIndex].Get(), m_pipelineState.Get(), IID_PPV_ARGS(&m_commandList))))
		return false;
	m_commandList->Close();

	const UINT vertexBufferSize = sizeof(Vertex) * MaxQuadCount * 6;
	D3D12_HEAP_PROPERTIES heapProps{};
	heapProps.Type = D3D12_HEAP_TYPE_UPLOAD;
	D3D12_RESOURCE_DESC bufferDesc{};
	bufferDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
	bufferDesc.Width = vertexBufferSize;
	bufferDesc.Height = 1;
	bufferDesc.DepthOrArraySize = 1;
	bufferDesc.MipLevels = 1;
	bufferDesc.SampleDesc.Count = 1;
	bufferDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

	if (FAILED(m_device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &bufferDesc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&m_vertexBuffer))))
		return false;

	D3D12_RANGE readRange{ 0, 0 };
	if (FAILED(m_vertexBuffer->Map(0, &readRange, reinterpret_cast<void**>(&m_mappedVertices))))
		return false;

	m_vertexBufferView.BufferLocation = m_vertexBuffer->GetGPUVirtualAddress();
	m_vertexBufferView.StrideInBytes = sizeof(Vertex);
	m_vertexBufferView.SizeInBytes = vertexBufferSize;
	return true;
}

void Dx12Renderer::BeginFrame()
{
	m_items.clear();
}

void Dx12Renderer::DrawLegacyBackBuffer(HDC hdc, UINT width, UINT height)
{
	if (!IsReady() || !hdc)
		return;

	DxTexture* texture = CreateOrUpdateHdcTexture(L"__legacy_back_buffer", hdc, width, height);
	if (!texture)
		return;

	RenderItem item{};
	item.Texture = texture;
	item.Dst = { 0, 0, static_cast<LONG>(width), static_cast<LONG>(height) };
	item.Src = { 0, 0, static_cast<LONG>(texture->Width), static_cast<LONG>(texture->Height) };
	item.Color[3] = 1.f;
	m_items.insert(m_items.begin(), item);
}

void Dx12Renderer::DrawTexture(Texture* texture, const RECT& dst, float alpha, const RECT* src)
{
	DrawTexture(GetOrCreateTexture(texture), dst, alpha, src);
}

void Dx12Renderer::DrawTexture(DxTexture* texture, const RECT& dst, float alpha, const RECT* src)
{
	if (!texture || m_items.size() >= MaxQuadCount)
		return;

	RenderItem item{};
	item.Texture = texture;
	item.Dst = dst;
	item.Color[3] = alpha;
	if (src)
		item.Src = *src;
	else
		item.Src = { 0, 0, static_cast<LONG>(texture->Width), static_cast<LONG>(texture->Height) };
	m_items.push_back(item);
}

void Dx12Renderer::DrawSolidRect(const RECT& dst, COLORREF color, float alpha)
{
	DxTexture* texture = GetWhiteTexture();
	if (!texture || m_items.size() >= MaxQuadCount)
		return;

	RenderItem item{};
	item.Texture = texture;
	item.Dst = dst;
	item.Src = { 0, 0, 1, 1 };
	item.Color[0] = GetRValue(color) / 255.f;
	item.Color[1] = GetGValue(color) / 255.f;
	item.Color[2] = GetBValue(color) / 255.f;
	item.Color[3] = alpha;
	m_items.push_back(item);
}

void Dx12Renderer::DrawText(const std::wstring& text, int x, int y, COLORREF color, int height, float alpha)
{
	if (text.empty())
		return;

	std::wstring key = L"__text:" + std::to_wstring(height) + L":" + std::to_wstring(color) + L":" + text;
	DxTexture* texture = CreateOrUpdateTextTexture(key, text, color, height);
	if (!texture)
		return;

	RECT dst = { x, y, x + static_cast<LONG>(texture->Width), y + static_cast<LONG>(texture->Height) };
	DrawTexture(texture, dst, alpha, nullptr);
}

void Dx12Renderer::EndFrame()
{
	if (!IsReady())
		return;

	m_commandAllocators[m_frameIndex]->Reset();
	m_commandList->Reset(m_commandAllocators[m_frameIndex].Get(), m_pipelineState.Get());

	D3D12_RESOURCE_BARRIER barrier = Transition(m_renderTargets[m_frameIndex].Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
	m_commandList->ResourceBarrier(1, &barrier);

	D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = m_rtvHeap->GetCPUDescriptorHandleForHeapStart();
	rtvHandle.ptr += static_cast<SIZE_T>(m_frameIndex) * m_rtvDescriptorSize;
	m_commandList->OMSetRenderTargets(1, &rtvHandle, FALSE, nullptr);

	const float clearColor[] = { 1.f, 1.f, 1.f, 1.f };
	m_commandList->ClearRenderTargetView(rtvHandle, clearColor, 0, nullptr);

	D3D12_VIEWPORT viewport{ 0.f, 0.f, static_cast<float>(m_width), static_cast<float>(m_height), 0.f, 1.f };
	D3D12_RECT scissor{ 0, 0, static_cast<LONG>(m_width), static_cast<LONG>(m_height) };
	m_commandList->SetGraphicsRootSignature(m_rootSignature.Get());
	ID3D12DescriptorHeap* heaps[] = { m_srvHeap.Get() };
	m_commandList->SetDescriptorHeaps(1, heaps);
	m_commandList->RSSetViewports(1, &viewport);
	m_commandList->RSSetScissorRects(1, &scissor);
	m_commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	m_commandList->IASetVertexBuffers(0, 1, &m_vertexBufferView);

	UINT vertexOffset = 0;
	for (const RenderItem& item : m_items)
	{
		if (!item.Texture)
			continue;

		float left = (static_cast<float>(item.Dst.left) / m_width) * 2.f - 1.f;
		float right = (static_cast<float>(item.Dst.right) / m_width) * 2.f - 1.f;
		float top = 1.f - (static_cast<float>(item.Dst.top) / m_height) * 2.f;
		float bottom = 1.f - (static_cast<float>(item.Dst.bottom) / m_height) * 2.f;

		float u0 = static_cast<float>(item.Src.left) / item.Texture->Width;
		float v0 = static_cast<float>(item.Src.top) / item.Texture->Height;
		float u1 = static_cast<float>(item.Src.right) / item.Texture->Width;
		float v1 = static_cast<float>(item.Src.bottom) / item.Texture->Height;

		Vertex verts[6] =
		{
			{ left, top, u0, v0, item.Color[0], item.Color[1], item.Color[2], item.Color[3] },
			{ right, top, u1, v0, item.Color[0], item.Color[1], item.Color[2], item.Color[3] },
			{ left, bottom, u0, v1, item.Color[0], item.Color[1], item.Color[2], item.Color[3] },
			{ left, bottom, u0, v1, item.Color[0], item.Color[1], item.Color[2], item.Color[3] },
			{ right, top, u1, v0, item.Color[0], item.Color[1], item.Color[2], item.Color[3] },
			{ right, bottom, u1, v1, item.Color[0], item.Color[1], item.Color[2], item.Color[3] },
		};

		memcpy(m_mappedVertices + vertexOffset, verts, sizeof(verts));
		m_commandList->SetGraphicsRootDescriptorTable(0, item.Texture->GpuSrv);
		m_commandList->DrawInstanced(6, 1, vertexOffset, 0);
		vertexOffset += 6;
	}

	barrier = Transition(m_renderTargets[m_frameIndex].Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
	m_commandList->ResourceBarrier(1, &barrier);
	m_commandList->Close();

	ID3D12CommandList* commandLists[] = { m_commandList.Get() };
	m_commandQueue->ExecuteCommandLists(_countof(commandLists), commandLists);
	m_swapChain->Present(1, 0);
	MoveToNextFrame();
}

Dx12Renderer::DxTexture* Dx12Renderer::GetOrCreateTexture(Texture* texture)
{
	if (!texture)
		return nullptr;

	auto iter = m_textureCache.find(texture);
	if (iter != m_textureCache.end())
		return iter->second;

	std::vector<uint8> pixels;
	if (!CopyHdcPixels(texture->GetTextureDC(), texture->GetWidth(), texture->GetHeight(), pixels))
		return nullptr;

	DxTexture* dxTexture = nullptr;
	if (!CreateTextureFromPixels(L"", pixels.data(), texture->GetWidth(), texture->GetHeight(), dxTexture))
		return nullptr;

	m_textureCache.insert({ texture, dxTexture });
	return dxTexture;
}

Dx12Renderer::DxTexture* Dx12Renderer::CreateOrUpdateTextTexture(const std::wstring& key, const std::wstring& text, COLORREF color, int height)
{
	auto iter = m_dynamicTextures.find(key);
	if (iter != m_dynamicTextures.end())
		return iter->second;

	std::vector<uint8> pixels;
	UINT width = 0;
	UINT textHeight = 0;
	if (!RasterizeText(text, color, height, pixels, width, textHeight))
		return nullptr;

	DxTexture* texture = nullptr;
	if (!CreateTextureFromPixels(key, pixels.data(), width, textHeight, texture))
		return nullptr;

	m_dynamicTextures.insert({ key, texture });
	return texture;
}

Dx12Renderer::DxTexture* Dx12Renderer::CreateOrUpdateHdcTexture(const std::wstring& key, HDC hdc, UINT width, UINT height)
{
	std::vector<uint8> pixels;
	if (!CopyHdcPixels(hdc, width, height, pixels))
		return nullptr;

	auto iter = m_dynamicTextures.find(key);
	if (iter != m_dynamicTextures.end())
	{
		UpdateTextureFromPixels(iter->second, pixels.data(), width, height);
		return iter->second;
	}

	DxTexture* texture = nullptr;
	if (!CreateTextureFromPixels(key, pixels.data(), width, height, texture))
		return nullptr;

	m_dynamicTextures.insert({ key, texture });
	return texture;
}

Dx12Renderer::DxTexture* Dx12Renderer::GetWhiteTexture()
{
	const std::wstring key = L"__white_1x1";
	auto iter = m_dynamicTextures.find(key);
	if (iter != m_dynamicTextures.end())
		return iter->second;

	uint8 pixels[4] = { 255, 255, 255, 255 };
	DxTexture* texture = nullptr;
	if (!CreateTextureFromPixels(key, pixels, 1, 1, texture))
		return nullptr;

	m_dynamicTextures.insert({ key, texture });
	return texture;
}

bool Dx12Renderer::CreateTextureFromPixels(const std::wstring&, const uint8* pixels, UINT width, UINT height, DxTexture*& outTexture)
{
	if (!pixels || width == 0 || height == 0 || m_srvUsed >= MaxSrvCount)
		return false;

	DxTexture* texture = new DxTexture;
	texture->Width = width;
	texture->Height = height;

	D3D12_HEAP_PROPERTIES defaultHeap{};
	defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;
	D3D12_RESOURCE_DESC textureDesc{};
	textureDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
	textureDesc.Width = width;
	textureDesc.Height = height;
	textureDesc.DepthOrArraySize = 1;
	textureDesc.MipLevels = 1;
	textureDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	textureDesc.SampleDesc.Count = 1;
	textureDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;

	if (FAILED(m_device->CreateCommittedResource(&defaultHeap, D3D12_HEAP_FLAG_NONE, &textureDesc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&texture->Resource))))
	{
		delete texture;
		return false;
	}

	D3D12_RESOURCE_DESC uploadDesc{};
	uploadDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
	uploadDesc.Width = static_cast<UINT64>(Align(width * 4, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT)) * height;
	uploadDesc.Height = 1;
	uploadDesc.DepthOrArraySize = 1;
	uploadDesc.MipLevels = 1;
	uploadDesc.SampleDesc.Count = 1;
	uploadDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

	D3D12_HEAP_PROPERTIES uploadHeap{};
	uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;
	if (FAILED(m_device->CreateCommittedResource(&uploadHeap, D3D12_HEAP_FLAG_NONE, &uploadDesc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&texture->Upload))))
	{
		delete texture;
		return false;
	}

	texture->CpuSrv = AllocateSrv(texture->GpuSrv);

	D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
	srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
	srvDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
	srvDesc.Texture2D.MipLevels = 1;
	m_device->CreateShaderResourceView(texture->Resource.Get(), &srvDesc, texture->CpuSrv);

	if (!UpdateTextureFromPixels(texture, pixels, width, height))
	{
		delete texture;
		return false;
	}

	outTexture = texture;
	return true;
}

bool Dx12Renderer::UpdateTextureFromPixels(DxTexture* texture, const uint8* pixels, UINT width, UINT height)
{
	if (!texture || !pixels || texture->Width != width || texture->Height != height)
		return false;

	UINT64 uploadBufferSize = 0;
	D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
	UINT numRows = 0;
	UINT64 rowSize = 0;
	D3D12_RESOURCE_DESC desc = texture->Resource->GetDesc();
	m_device->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, &numRows, &rowSize, &uploadBufferSize);

	uint8* mapped = nullptr;
	D3D12_RANGE readRange{ 0, 0 };
	if (FAILED(texture->Upload->Map(0, &readRange, reinterpret_cast<void**>(&mapped))))
		return false;

	for (UINT y = 0; y < height; ++y)
		memcpy(mapped + footprint.Offset + y * footprint.Footprint.RowPitch, pixels + y * width * 4, width * 4);
	texture->Upload->Unmap(0, nullptr);

	m_commandAllocators[m_frameIndex]->Reset();
	m_commandList->Reset(m_commandAllocators[m_frameIndex].Get(), nullptr);

	D3D12_TEXTURE_COPY_LOCATION dst{};
	dst.pResource = texture->Resource.Get();
	dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
	dst.SubresourceIndex = 0;

	D3D12_TEXTURE_COPY_LOCATION src{};
	src.pResource = texture->Upload.Get();
	src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
	src.PlacedFootprint = footprint;

	if (texture->Uploaded)
	{
		D3D12_RESOURCE_BARRIER toCopy = Transition(texture->Resource.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
		m_commandList->ResourceBarrier(1, &toCopy);
	}
	m_commandList->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
	D3D12_RESOURCE_BARRIER toSrv = Transition(texture->Resource.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	m_commandList->ResourceBarrier(1, &toSrv);
	m_commandList->Close();

	ID3D12CommandList* commandLists[] = { m_commandList.Get() };
	m_commandQueue->ExecuteCommandLists(1, commandLists);
	WaitForGpu();
	texture->Uploaded = true;
	return true;
}

bool Dx12Renderer::CopyHdcPixels(HDC hdc, UINT width, UINT height, std::vector<uint8>& pixels)
{
	if (!hdc || width == 0 || height == 0)
		return false;

	pixels.resize(static_cast<size_t>(width) * height * 4);

	BITMAPINFO bi{};
	bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	bi.bmiHeader.biWidth = static_cast<LONG>(width);
	bi.bmiHeader.biHeight = -static_cast<LONG>(height);
	bi.bmiHeader.biPlanes = 1;
	bi.bmiHeader.biBitCount = 32;
	bi.bmiHeader.biCompression = BI_RGB;

	if (GetDIBits(hdc, (HBITMAP)GetCurrentObject(hdc, OBJ_BITMAP), 0, height, pixels.data(), &bi, DIB_RGB_COLORS) == 0)
		return false;

	for (size_t i = 0; i < pixels.size(); i += 4)
	{
		std::swap(pixels[i + 0], pixels[i + 2]);
		bool colorKey = pixels[i + 0] == 255 && pixels[i + 1] == 0 && pixels[i + 2] == 255;
		pixels[i + 3] = colorKey ? 0 : 255;
	}
	return true;
}

bool Dx12Renderer::RasterizeText(const std::wstring& text, COLORREF color, int height, std::vector<uint8>& pixels, UINT& width, UINT& outHeight)
{
	HDC screen = GetDC(nullptr);
	HDC dc = CreateCompatibleDC(screen);
	HFONT font = CreateFontW(height, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, HANGEUL_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Malgun Gothic");
	HGDIOBJ oldFont = SelectObject(dc, font);

	SIZE size{};
	GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &size);
	width = std::max<UINT>(1, static_cast<UINT>(size.cx + 4));
	outHeight = std::max<UINT>(1, static_cast<UINT>(size.cy + 4));

	BITMAPINFO bi{};
	bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	bi.bmiHeader.biWidth = static_cast<LONG>(width);
	bi.bmiHeader.biHeight = -static_cast<LONG>(outHeight);
	bi.bmiHeader.biPlanes = 1;
	bi.bmiHeader.biBitCount = 32;
	bi.bmiHeader.biCompression = BI_RGB;

	void* bits = nullptr;
	HBITMAP bitmap = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
	HGDIOBJ oldBitmap = SelectObject(dc, bitmap);

	RECT rc{ 0, 0, static_cast<LONG>(width), static_cast<LONG>(outHeight) };
	HBRUSH clearBrush = CreateSolidBrush(RGB(0, 0, 0));
	FillRect(dc, &rc, clearBrush);
	DeleteObject(clearBrush);

	SetBkMode(dc, TRANSPARENT);
	SetTextColor(dc, RGB(255, 255, 255));
	TextOutW(dc, 2, 2, text.c_str(), static_cast<int>(text.size()));

	pixels.resize(static_cast<size_t>(width) * outHeight * 4);
	memcpy(pixels.data(), bits, pixels.size());

	for (size_t i = 0; i < pixels.size(); i += 4)
	{
		uint8 b = pixels[i + 0];
		uint8 g = pixels[i + 1];
		uint8 r = pixels[i + 2];
		uint8 a = std::max(r, std::max(g, b));
		pixels[i + 0] = GetRValue(color);
		pixels[i + 1] = GetGValue(color);
		pixels[i + 2] = GetBValue(color);
		pixels[i + 3] = a;
	}

	SelectObject(dc, oldBitmap);
	SelectObject(dc, oldFont);
	DeleteObject(bitmap);
	DeleteObject(font);
	DeleteDC(dc);
	ReleaseDC(nullptr, screen);
	return true;
}

D3D12_CPU_DESCRIPTOR_HANDLE Dx12Renderer::AllocateSrv(D3D12_GPU_DESCRIPTOR_HANDLE& gpuHandle)
{
	D3D12_CPU_DESCRIPTOR_HANDLE cpu = m_srvHeap->GetCPUDescriptorHandleForHeapStart();
	D3D12_GPU_DESCRIPTOR_HANDLE gpu = m_srvHeap->GetGPUDescriptorHandleForHeapStart();
	cpu.ptr += static_cast<SIZE_T>(m_srvUsed) * m_srvDescriptorSize;
	gpu.ptr += static_cast<UINT64>(m_srvUsed) * m_srvDescriptorSize;
	gpuHandle = gpu;
	++m_srvUsed;
	return cpu;
}

void Dx12Renderer::WaitForGpu()
{
	if (!m_commandQueue || !m_fence || !m_fenceEvent)
		return;

	const UINT64 fenceValue = m_fenceValues[m_frameIndex];
	ThrowIfFailed(m_commandQueue->Signal(m_fence.Get(), fenceValue));
	ThrowIfFailed(m_fence->SetEventOnCompletion(fenceValue, m_fenceEvent));
	WaitForSingleObjectEx(m_fenceEvent, INFINITE, FALSE);
	++m_fenceValues[m_frameIndex];
}

void Dx12Renderer::MoveToNextFrame()
{
	const UINT64 currentFenceValue = m_fenceValues[m_frameIndex];
	ThrowIfFailed(m_commandQueue->Signal(m_fence.Get(), currentFenceValue));

	m_frameIndex = m_swapChain->GetCurrentBackBufferIndex();
	if (m_fence->GetCompletedValue() < m_fenceValues[m_frameIndex])
	{
		ThrowIfFailed(m_fence->SetEventOnCompletion(m_fenceValues[m_frameIndex], m_fenceEvent));
		WaitForSingleObjectEx(m_fenceEvent, INFINITE, FALSE);
	}

	m_fenceValues[m_frameIndex] = currentFenceValue + 1;
}
