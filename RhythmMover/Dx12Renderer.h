#pragma once

#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <unordered_map>

class Texture;

class Dx12Renderer
{
	DECLARE_SINGLE(Dx12Renderer);

public:
	struct DxTexture
	{
		Microsoft::WRL::ComPtr<ID3D12Resource> Resource;
		Microsoft::WRL::ComPtr<ID3D12Resource> Upload;
		D3D12_CPU_DESCRIPTOR_HANDLE CpuSrv{};
		D3D12_GPU_DESCRIPTOR_HANDLE GpuSrv{};
		UINT Width = 0;
		UINT Height = 0;
		bool Uploaded = false;
	};

	bool Init(HWND hWnd, UINT width, UINT height);
	void Release();
	bool IsReady() const { return m_device != nullptr; }

	void BeginFrame();
	void DrawLegacyBackBuffer(HDC hdc, UINT width, UINT height);
	void DrawTexture(Texture* texture, const RECT& dst, float alpha = 1.f, const RECT* src = nullptr);
	void DrawTexture(DxTexture* texture, const RECT& dst, float alpha = 1.f, const RECT* src = nullptr);
	void DrawSolidRect(const RECT& dst, COLORREF color, float alpha = 1.f);
	void DrawText(const std::wstring& text, int x, int y, COLORREF color, int height = 28, float alpha = 1.f);
	void EndFrame();

	DxTexture* GetOrCreateTexture(Texture* texture);
	DxTexture* CreateOrUpdateTextTexture(const std::wstring& key, const std::wstring& text, COLORREF color, int height);
	DxTexture* CreateOrUpdateHdcTexture(const std::wstring& key, HDC hdc, UINT width, UINT height);
	DxTexture* GetWhiteTexture();

private:
	struct RenderItem
	{
		DxTexture* Texture = nullptr;
		RECT Dst{};
		RECT Src{};
		float Color[4] = { 1.f, 1.f, 1.f, 1.f };
	};

	struct Vertex
	{
		float X;
		float Y;
		float U;
		float V;
		float R;
		float G;
		float B;
		float A;
	};

	bool CreateDeviceObjects(HWND hWnd);
	bool CreatePipeline();
	bool CreateFrameResources();
	bool CreateTextureFromPixels(const std::wstring& key, const uint8* pixels, UINT width, UINT height, DxTexture*& outTexture);
	bool UpdateTextureFromPixels(DxTexture* texture, const uint8* pixels, UINT width, UINT height);
	bool CopyHdcPixels(HDC hdc, UINT width, UINT height, std::vector<uint8>& pixels);
	bool RasterizeText(const std::wstring& text, COLORREF color, int height, std::vector<uint8>& pixels, UINT& width, UINT& outHeight);
	void WaitForGpu();
	void MoveToNextFrame();
	D3D12_CPU_DESCRIPTOR_HANDLE AllocateSrv(D3D12_GPU_DESCRIPTOR_HANDLE& gpuHandle);

private:
	static constexpr UINT FrameCount = 2;
	static constexpr UINT MaxSrvCount = 512;
	static constexpr UINT MaxQuadCount = 4096;

	UINT m_width = 0;
	UINT m_height = 0;
	UINT m_frameIndex = 0;
	UINT m_rtvDescriptorSize = 0;
	UINT m_srvDescriptorSize = 0;
	UINT m_srvUsed = 0;
	UINT64 m_fenceValues[FrameCount] = {};
	HANDLE m_fenceEvent = nullptr;

	Microsoft::WRL::ComPtr<IDXGIFactory4> m_factory;
	Microsoft::WRL::ComPtr<ID3D12Device> m_device;
	Microsoft::WRL::ComPtr<ID3D12CommandQueue> m_commandQueue;
	Microsoft::WRL::ComPtr<IDXGISwapChain3> m_swapChain;
	Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_rtvHeap;
	Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_srvHeap;
	Microsoft::WRL::ComPtr<ID3D12Resource> m_renderTargets[FrameCount];
	Microsoft::WRL::ComPtr<ID3D12CommandAllocator> m_commandAllocators[FrameCount];
	Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> m_commandList;
	Microsoft::WRL::ComPtr<ID3D12Fence> m_fence;
	Microsoft::WRL::ComPtr<ID3D12RootSignature> m_rootSignature;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_pipelineState;
	Microsoft::WRL::ComPtr<ID3D12Resource> m_vertexBuffer;
	Vertex* m_mappedVertices = nullptr;
	D3D12_VERTEX_BUFFER_VIEW m_vertexBufferView{};

	std::vector<RenderItem> m_items;
	std::unordered_map<Texture*, DxTexture*> m_textureCache;
	std::unordered_map<std::wstring, DxTexture*> m_dynamicTextures;
};
