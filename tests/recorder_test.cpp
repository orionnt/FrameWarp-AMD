// The recorder by itself: known pictures through it and back from its files.
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include "../src/recorder.h"
#include <cstdio>
#include <vector>
using Microsoft::WRL::ComPtr;
int fails = 0;
#define CHECK(x) do { const bool ok = (x); printf("%s  %s\n", ok ? "ok  " : "FAIL", #x); if (!ok) fails++; } while (0)
int main()
{
	ComPtr<ID3D12Device> device;
	if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device)))) { printf("no device\n"); return 1; }
	D3D12_COMMAND_QUEUE_DESC q = {};
	ComPtr<ID3D12CommandQueue> queue; device->CreateCommandQueue(&q, IID_PPV_ARGS(&queue));
	ComPtr<ID3D12CommandAllocator> alloc; device->CreateCommandAllocator(q.Type, IID_PPV_ARGS(&alloc));
	ComPtr<ID3D12GraphicsCommandList> list; device->CreateCommandList(0, q.Type, alloc.Get(), nullptr, IID_PPV_ARGS(&list));
	ComPtr<ID3D12Fence> fence; device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
	const auto make = [&](D3D12_HEAP_TYPE type, D3D12_RESOURCE_DESC desc, D3D12_RESOURCE_STATES state) {
		D3D12_HEAP_PROPERTIES heap = {}; heap.Type = type; ComPtr<ID3D12Resource> made;
		device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&made)); return made; };
	const auto buffer = [](uint64_t bytes) { D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = bytes;
		d.Height = d.DepthOrArraySize = d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; return d; };
	const DXGI_FORMAT formats[4] = {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R8_UNORM, DXGI_FORMAT_R16G16B16A16_FLOAT};
	const uint32_t W[4] = {3840, 1920, 1920, 1920}, H[4] = {2160, 1080, 1080, 1080}, B[4] = {4, 4, 1, 8};
	ComPtr<ID3D12Resource> tex[4], up[4];
	const D3D12_RESOURCE_STATES REST = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
	const auto value = [](int i, uint32_t x, uint32_t y) { return static_cast<uint8_t>(x * 7 + y * 13 + i * 31 + (x >> 8)); };
	for (int i = 0; i < 4; i++)
	{
		D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = W[i]; d.Height = H[i]; d.DepthOrArraySize = d.MipLevels = 1; d.Format = formats[i]; d.SampleDesc.Count = 1;
		tex[i] = make(D3D12_HEAP_TYPE_DEFAULT, d, D3D12_RESOURCE_STATE_COPY_DEST);
		D3D12_PLACED_SUBRESOURCE_FOOTPRINT p; uint64_t bytes; device->GetCopyableFootprints(&d, 0, 1, 0, &p, nullptr, nullptr, &bytes);
		up[i] = make(D3D12_HEAP_TYPE_UPLOAD, buffer(bytes), D3D12_RESOURCE_STATE_GENERIC_READ);
		uint8_t *map; up[i]->Map(0, nullptr, reinterpret_cast<void **>(&map));
		for (uint32_t y = 0; y < H[i]; y++) for (uint32_t x = 0; x < W[i] * B[i]; x++) map[y * p.Footprint.RowPitch + x] = value(i, x, y);
		D3D12_TEXTURE_COPY_LOCATION s = {}, t = {}; s.pResource = up[i].Get(); s.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; s.PlacedFootprint = p; t.pResource = tex[i].Get();
		list->CopyTextureRegion(&t, 0, 0, 0, &s, nullptr);
		D3D12_RESOURCE_BARRIER b = {}; b.Transition = {tex[i].Get(), 0, D3D12_RESOURCE_STATE_COPY_DEST, REST}; list->ResourceBarrier(1, &b);
	}
	wchar_t temp[MAX_PATH]; GetTempPathW(MAX_PATH, temp);
	const std::wstring folder = std::wstring(temp) + L"framewarp-recorder-test\\";
	Recorder r;
	CHECK(!r.begin("too early"));
	r.prepare(device.Get(), folder, 250ull << 20);
	for (int i = 0; i < 500 && r.state() == Recorder::Making; i++) Sleep(10);
	CHECK(r.state() == Recorder::Ready);
	CHECK(r.begin("test"));
	CardTimer timer; CHECK(timer.make(device.Get()));
	const char *names[4] = {"scene", "depth", "mask", "motion"};
	uint32_t frames = 0;
	uint64_t value_sent = 0;
	for (uint32_t f = 100; f < 140 && !r.full(); f++)
	{
		timer.before(list.Get());
		bool all = true;
		for (int i = 0; i < 4; i++) all = r.texture(list.Get(), f, 0, names[i], tex[i].Get(), REST) && all;
		timer.after(list.Get());
		const double some[3] = {1.5, -2.25, 1e-9}; r.numbers(f, 0, "place", some, 3);
		r.bytes(list.Get(), f, 0, "cameras", up[0].Get(), 128);
		frames += all;
		list->Close(); ID3D12CommandList *l[] = {list.Get()}; queue->ExecuteCommandLists(1, l); queue->Signal(fence.Get(), ++value_sent);
		const HANDLE e = CreateEventW(nullptr, FALSE, FALSE, nullptr); fence->SetEventOnCompletion(value_sent, e); WaitForSingleObject(e, 5000); CloseHandle(e);
		alloc->Reset(); list->Reset(alloc.Get(), nullptr);
	}
	printf("%u whole frames before it was full\n", frames);
	CHECK(frames >= 3 && r.full());
	r.sent(value_sent);
	CHECK(!r.look(value_sent - 1));
	CHECK(r.look(fence->GetCompletedValue()));
	for (int i = 0; i < 1000 && r.state() != Recorder::Ready; i++) Sleep(10);
	CHECK(r.written() == 1);
	FILE *text = _wfopen((folder + L"00\\index.txt").c_str(), L"rb"), *data = _wfopen((folder + L"00\\data.bin").c_str(), L"rb");
	CHECK(text != nullptr && data != nullptr);
	char line[512]; int textures = 0, wrong = 0, numbers = 0;
	while (text && fgets(line, sizeof(line), text))
	{
		unsigned f, p, form, h, pitch; unsigned long long w, off; char name[32];
		if (sscanf(line, "T %u %u %31s %u %llu %u %llu %u", &f, &p, name, &form, &w, &h, &off, &pitch) == 8)
		{
			int i = 0; while (strcmp(names[i], name)) i++;
			if (form != formats[i] || w != W[i] || h != H[i]) wrong++;
			std::vector<uint8_t> row(W[i] * B[i]);
			for (uint32_t y = 0; y < h; y += 97) { _fseeki64(data, off + static_cast<uint64_t>(y) * pitch, SEEK_SET); fread(row.data(), 1, row.size(), data);
				for (uint32_t x = 0; x < row.size(); x++) wrong += row[x] != value(i, x, y); }
			textures++;
		}
		double a, b, c;
		if (sscanf(line, "N %u %u place %lg %lg %lg", &f, &p, &a, &b, &c) == 5) numbers += a == 1.5 && b == -2.25 && c == 1e-9;
	}
	printf("%d textures read back, %d bytes wrong, %d numbers\n", textures, wrong, numbers);
	CHECK(textures >= 12 && wrong == 0 && numbers >= 3);
	if (text) fclose(text); if (data) fclose(data);
	CHECK(r.begin("again"));
	DeleteFileW((folder + L"00\\index.txt").c_str()); DeleteFileW((folder + L"00\\data.bin").c_str()); RemoveDirectoryW((folder + L"00").c_str()); RemoveDirectoryW(folder.c_str());
	printf(fails ? "FAILED\n" : "ALL PASSED\n");
	return fails;
}
