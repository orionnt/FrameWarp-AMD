// The new warp on frames recorded in the game (see recorder.h): replay_test <run folder> <folder for the pictures> [nofiles [measured passes]]
// For every frame: its two pictures as they would be shown, and one warped to the next frame's own camera, a whole frame
// on ("next"), which can be held against what the game drew then.
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include "../src/realwarp.h"
#include <DirectXMath.h>
#include "../src/latewarp.h"
#ifdef OLD_SCENE
#include "../build/oldsrc/late_scene.h"
#else
#include "../src/late_scene.h"
#endif
#include "../src/latewarp.h"
#include <cstdarg>
#include <cstdlib>
#include <cstdio>
#include <algorithm>
#include <fstream>
#include <map>
#include <sstream>
#include <vector>
using Microsoft::WRL::ComPtr;
void logf(const char *fmt, ...) { va_list a; va_start(a, fmt); vprintf(fmt, a); va_end(a); printf("\n"); }
struct Kept { int format; uint32_t w, h, pitch; uint64_t at; };
int main(int argc, char **argv)
{
	if (argc < 3) return 2;
	setvbuf(stdout, nullptr, _IONBF, 0);
	const std::string run = argv[1], out = argv[2];
	const bool files = argc < 4;
	// A repeated timing run gets one unmeasured pass for shader and GPU warmup.
	const int passes = argc > 4 ? std::atoi(argv[4]) : 1;
	if (passes < 1 || passes > 1000) return 2;
	std::map<std::string, Kept> tex; std::map<std::string, std::vector<double>> num; std::vector<int> frames;
	{
		std::ifstream in(run + "\\index.txt"); std::string line;
		while (std::getline(in, line))
		{
			std::istringstream w(line); std::string k, name; int f, p; w >> k; if (k == "#") continue; w >> f >> p >> name;
			if (frames.empty() || frames.back() != f) if (std::find(frames.begin(), frames.end(), f) == frames.end()) frames.push_back(f);
			const std::string key = std::to_string(f) + "." + std::to_string(p) + "." + name;
			if (k == "T") { Kept t; w >> t.format >> t.w >> t.h >> t.at >> t.pitch; tex[key] = t; }
			else if (k == "N") { double v; while (w >> v) num[key].push_back(v); }
		}
	}
	const HANDLE file = CreateFileA((run + "\\data.bin").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
	const HANDLE mapping = CreateFileMappingA(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
	const uint8_t *data = static_cast<const uint8_t *>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0));
	if (data == nullptr) { printf("no data\n"); return 1; }
	if (GetEnvironmentVariableA("DEBUG_LAYER", nullptr, 0)) { ComPtr<ID3D12Debug> d; if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&d)))) { d->EnableDebugLayer(); printf("debug layer on\n"); } }
	ComPtr<ID3D12Device> device;
	if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device)))) { printf("no device\n"); return 1; }
	D3D12_COMMAND_QUEUE_DESC q = {};
	ComPtr<ID3D12CommandQueue> queue; device->CreateCommandQueue(&q, IID_PPV_ARGS(&queue));
	ComPtr<ID3D12CommandAllocator> alloc; device->CreateCommandAllocator(q.Type, IID_PPV_ARGS(&alloc));
	ComPtr<ID3D12GraphicsCommandList> list; device->CreateCommandList(0, q.Type, alloc.Get(), nullptr, IID_PPV_ARGS(&list));
	ComPtr<ID3D12Fence> fence; device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)); uint64_t value = 0;
	const auto send = [&] {
		list->Close(); ID3D12CommandList *l[] = {list.Get()}; queue->ExecuteCommandLists(1, l); queue->Signal(fence.Get(), ++value);
		const HANDLE e = CreateEventW(nullptr, FALSE, FALSE, nullptr); fence->SetEventOnCompletion(value, e); WaitForSingleObject(e, 20000); CloseHandle(e);
		if (FAILED(device->GetDeviceRemovedReason())) { printf("FAIL device lost\n"); ExitProcess(1); }
		ComPtr<ID3D12InfoQueue> said; if (SUCCEEDED(device.As(&said))) { for (UINT64 i = 0; i < (std::min)(said->GetNumStoredMessages(), UINT64(12)); i++) { SIZE_T n = 0; said->GetMessage(i, nullptr, &n); std::vector<char> b(n); auto *m = reinterpret_cast<D3D12_MESSAGE *>(b.data()); said->GetMessage(i, m, &n); if (m->Severity <= D3D12_MESSAGE_SEVERITY_WARNING) printf("D3D12: %.400s\n", m->pDescription); } said->ClearStoredMessages(); }
		alloc->Reset(); list->Reset(alloc.Get(), nullptr); };
	const auto make = [&](D3D12_HEAP_TYPE type, D3D12_RESOURCE_DESC desc, D3D12_RESOURCE_STATES state) {
		D3D12_HEAP_PROPERTIES heap = {}; heap.Type = type; ComPtr<ID3D12Resource> made; device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&made)); return made; };
	const auto buffer = [](uint64_t bytes) { D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = bytes; d.Height = d.DepthOrArraySize = d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; return d; };
	const auto flat = [](uint32_t w, uint32_t h, DXGI_FORMAT f, bool uav) { D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = w; d.Height = h; d.DepthOrArraySize = d.MipLevels = 1; d.Format = f; d.SampleDesc.Count = 1; if (uav) d.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS; return d; };
	const D3D12_RESOURCE_STATES REST = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
	const auto change = [&](ID3D12Resource *r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) { D3D12_RESOURCE_BARRIER t = {}; t.Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, a, b}; list->ResourceBarrier(1, &t); };
	RealWarp warp; std::string why;
	const bool late = GetEnvironmentVariableA("LATE_SCENE", nullptr, 0) != 0;
	LateScene scenePass;
	if ((late && !scenePass.init(device.Get(),why)) || !warp.init(device.Get(), why)) { printf("FAIL %s\n", why.c_str()); return 1; }
	ComPtr<ID3D12QueryHeap> times; D3D12_QUERY_HEAP_DESC qd = {D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 16, 0}; device->CreateQueryHeap(&qd, IID_PPV_ARGS(&times));
	ComPtr<ID3D12QueryHeap> passes_heap; qd.Count = 128; device->CreateQueryHeap(&qd, IID_PPV_ARGS(&passes_heap)); const auto passes_told = make(D3D12_HEAP_TYPE_READBACK, buffer(1024), D3D12_RESOURCE_STATE_COPY_DEST); uint64_t *pass_ticks; passes_told->Map(0, nullptr, reinterpret_cast<void **>(&pass_ticks)); std::map<std::string, double> by_pass;
	const auto told = make(D3D12_HEAP_TYPE_READBACK, buffer(256), D3D12_RESOURCE_STATE_COPY_DEST); uint64_t *ticks; told->Map(0, nullptr, reinterpret_cast<void **>(&ticks)); uint64_t rate; queue->GetTimestampFrequency(&rate);
	const auto cameras = make(D3D12_HEAP_TYPE_UPLOAD, buffer(4096), D3D12_RESOURCE_STATE_GENERIC_READ); uint8_t *cams; cameras->Map(0, nullptr, reinterpret_cast<void **>(&cams));
	std::map<std::string, ComPtr<ID3D12Resource>> ours, ups; ComPtr<ID3D12Resource> shown[3], back;
	const auto upload = [&](const std::string &key, const char *name) -> ID3D12Resource * {
		const auto it = tex.find(key); if (it == tex.end()) return nullptr; const Kept &t = it->second;
		auto &r = ours[name]; auto &u = ups[name]; D3D12_RESOURCE_DESC d = flat(t.w, t.h, static_cast<DXGI_FORMAT>(t.format), false);
		D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp; UINT64 bytes, row; UINT rows; device->GetCopyableFootprints(&d, 0, 1, 0, &fp, &rows, &row, &bytes);
		if (r == nullptr) { r = make(D3D12_HEAP_TYPE_DEFAULT, d, REST); u = make(D3D12_HEAP_TYPE_UPLOAD, buffer(bytes), D3D12_RESOURCE_STATE_GENERIC_READ); }
		uint8_t *m; u->Map(0, nullptr, reinterpret_cast<void **>(&m)); for (uint32_t y = 0; y < t.h; y++) memcpy(m + static_cast<size_t>(y) * fp.Footprint.RowPitch, data + t.at + static_cast<uint64_t>(y) * t.pitch, static_cast<size_t>(row)); u->Unmap(0, nullptr);
		change(r.Get(), REST, D3D12_RESOURCE_STATE_COPY_DEST); D3D12_TEXTURE_COPY_LOCATION s = {}, o = {}; s.pResource = u.Get(); s.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; s.PlacedFootprint = fp; o.pResource = r.Get(); list->CopyTextureRegion(&o, 0, 0, 0, &s, nullptr); change(r.Get(), D3D12_RESOURCE_STATE_COPY_DEST, REST);
		return r.Get(); };
	const auto write = [&](ID3D12Resource *from, D3D12_RESOURCE_STATES state, const std::string &name) {
		D3D12_RESOURCE_DESC d = from->GetDesc(); D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp; UINT64 bytes, row; UINT rows; device->GetCopyableFootprints(&d, 0, 1, 0, &fp, &rows, &row, &bytes);
		if (back == nullptr) back = make(D3D12_HEAP_TYPE_READBACK, buffer(3840ull * 2160 * 4 + 65536), D3D12_RESOURCE_STATE_COPY_DEST);
		change(from, state, D3D12_RESOURCE_STATE_COPY_SOURCE); D3D12_TEXTURE_COPY_LOCATION s = {}, o = {}; o.pResource = back.Get(); o.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; o.PlacedFootprint = fp; s.pResource = from; list->CopyTextureRegion(&o, 0, 0, 0, &s, nullptr); change(from, D3D12_RESOURCE_STATE_COPY_SOURCE, state); send();
		uint8_t *m; back->Map(0, nullptr, reinterpret_cast<void **>(&m)); FILE *f = fopen((out + "\\" + name).c_str(), "wb"); for (UINT y = 0; y < rows; y++) fwrite(m + static_cast<size_t>(y) * fp.Footprint.RowPitch, 1, static_cast<size_t>(row), f); fclose(f); back->Unmap(0, nullptr); };
	const auto floats = [&](const std::string &key, float out16[16]) { const auto it = num.find(key); if (it == num.end() || it->second.size() != 16) return false; for (int i = 0; i < 16; i++) out16[i] = static_cast<float>(it->second[i]); return true; };
	// from a camera at p to one `step` further
	const auto camera = [&](int which, const float *view, const float *clip, const float *aimed, const float *aimed_clip, const double step[3]) {
		float a[16]; memcpy(a, aimed, 64); for (int k = 0; k < 3; k++) { double s = 0; for (int j = 0; j < 3; j++) s += step[j] * aimed[4 * j + k]; a[12 + k] = static_cast<float>(aimed[12 + k] - s); }
		float both[32]; Latewarp::buildMatrixBuffer(both, a, aimed_clip, view, clip); memcpy(cams + 256 * which, both, 128); };
	double sum[3] = {}; int counted = 0;
	for (size_t step = 0; step < frames.size() * (passes + (passes > 1)); step++)
	{
		const size_t n = step % frames.size();
		const std::string f = std::to_string(frames[n]) + ".0.", f1 = std::to_string(frames[n]) + ".1.";
		ID3D12Resource *const scene = upload(f + "scene", "scene"), *const layer = upload(f + "layer", "layer"), *const depth = upload(f + "depth", "depth"), *const motion = upload(f + "motion", "motion");
		if (scene == nullptr || depth == nullptr) continue;
		const D3D12_RESOURCE_DESC size = scene->GetDesc(), dsize = depth->GetDesc();
		for (auto &one : shown) if (one == nullptr) one = make(D3D12_HEAP_TYPE_DEFAULT, flat(static_cast<uint32_t>(size.Width), size.Height, DXGI_FORMAT_R8G8B8A8_UNORM, true), D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
		float view[16], clip[16], hud[16], aimed[2][16], aimed_clip[2][16];
		floats(f + "view", view); floats(f + "clip", clip); if (!floats(f + "hudview", hud)) memcpy(hud, view, 64);
		if (!floats(f + "aimed", aimed[0]) || !floats(f + "clip_aimed", aimed_clip[0])) { memcpy(aimed[0], view, 64); memcpy(aimed_clip[0], clip, 64); }
		if (!floats(f1 + "aimed", aimed[1]) || !floats(f1 + "clip_aimed", aimed_clip[1])) { memcpy(aimed[1], aimed[0], 64); memcpy(aimed_clip[1], aimed_clip[0], 64); }
		const std::vector<double> &pos = num[f + "pos"], &more = num[f + "more"];
		double first[3] = {}, last[3] = {};
		const double arm[3] = {0, 1.0, -5.5}; // right, up, forward
		if (n > 0)
		{
			const std::string prev = std::to_string(frames[n - 1]) + ".0.";
			for (int j = 0; j < 3; j++)
			{
				first[j] = 0.5 * (num[prev + "pos"][j] - pos[j]);
				if (more[6] != 0)
					for (int k = 0; k < 3; k++)
						first[j] += 0.5 * arm[k] * (view[4*j+k] - num[prev + "view"][4*j+k]);
			}
		}
		// (ORBIT: the view swung by so many degrees around what it looks at from outside, as the mouse does it. STILL: no turn at all.)
		char word[32];
		if (GetEnvironmentVariableA("ORBIT", word, sizeof(word)))
		{
			const double by = atof(word) * 3.14159265358979 / 180, c = cos(by), s = sin(by);
			double swing[3] = {};
			for (int p = 0; p < 2; p++)
			{
				memcpy(aimed[p], view, 64); memcpy(aimed_clip[p], clip, 64);
				for (int k = 0; k < 3; k++) { aimed[p][k] = static_cast<float>(c * view[k] - s * view[4 + k]); aimed[p][4 + k] = static_cast<float>(s * view[k] + c * view[4 + k]); }
			}
			for (int j = 0; j < 3; j++) for (int k = 0; k < 3; k++) swing[j] += arm[k] * (aimed[0][4 * j + k] - view[4 * j + k]);
			for (int j = 0; j < 3; j++) { first[j] += swing[j]; last[j] += swing[j]; }
		}
		camera(0, view, clip, aimed[0], aimed_clip[0], first); camera(1, view, clip, aimed[1], aimed_clip[1], last);
		const bool has_next = n + 1 < frames.size();
		if (has_next) { const std::string g = std::to_string(frames[n + 1]) + ".0."; float v[16], c[16]; floats(g + "view", v); floats(g + "clip", c); double whole[3]; for (int k = 0; k < 3; k++) whole[k] = num[g + "pos"][k] - pos[k]; camera(2, view, clip, v, c, whole); }
		RealWarp::Frame fr; fr.scene = scene; fr.layer = layer; fr.depth = depth; fr.motion = motion; fr.width = static_cast<uint32_t>(size.Width); fr.height = size.Height; fr.depthWidth = static_cast<uint32_t>(dsize.Width); fr.depthHeight = dsize.Height;
		fr.worldToView = view; fr.viewToClip = clip; fr.hudWorldToView = hud; fr.place = pos.data(); fr.motionScale[0] = static_cast<float>(more[3]); fr.motionScale[1] = static_cast<float>(more[4]); fr.firstPerson = more[6] == 0; const double local_arm[3] = {arm[0], arm[2], arm[1]}; fr.arm = fr.firstPerson ? nullptr : local_arm;
		// (Drawn scenes: the picture halfway from the frame before, as frame generation would make it. See late_scenes.py.)
		ID3D12Resource *half = nullptr;
		float half_view[16];
		// (HALF: a folder with FSR's own pictures between the frames. They are aimed at the camera of the frame left out there, which
		// tells what is right; HALF_TO=0 or 1: at that of the frame before or of this one.)
		double mid_at[3] = {}, follows[3] = {};
		char halves[260];
		const bool fsr_half = n > 0 && GetEnvironmentVariableA("HALF", halves, sizeof(halves)) != 0;
		if (fsr_half)
		{
			const std::string prev = std::to_string(frames[n - 1]) + ".0.";
			float was[16], turned[16]; floats(prev + "view", was);
			// (Halfway: the rotation nearest to the mean. The game's axes are mirrored, which a quaternion cannot tell.)
			DirectX::XMMATRIX m = (DirectX::XMLoadFloat4x4(reinterpret_cast<DirectX::XMFLOAT4X4 *>(was)) + DirectX::XMLoadFloat4x4(reinterpret_cast<DirectX::XMFLOAT4X4 *>(view))) * 0.5f;
			for (int i = 0; i < 12; i++) m = (m + DirectX::XMMatrixTranspose(DirectX::XMMatrixInverse(nullptr, m))) * 0.5f;
			DirectX::XMStoreFloat4x4(reinterpret_cast<DirectX::XMFLOAT4X4 *>(turned), m);
			memcpy(half_view, turned, 64);
			const auto swung = [&](const float *v, int j) { double s = 0; if (!fr.firstPerson) for (int k = 0; k < 3; k++) s += arm[k] * v[4 * j + k]; return s; };
			for (int j = 0; j < 3; j++)
			{
				const double p1 = pos[j] - swung(view, j), p0 = num[prev + "pos"][j] - swung(was, j);
				follows[j] = p1 - p0; mid_at[j] = 0.5 * (p0 + p1) + swung(half_view, j);
			}
		}
		if (FILE *from = late && (fsr_half || floats(f + "halfview", half_view)) ? fopen((std::string(fsr_half ? halves : argv[1]) + "\\half" + std::to_string(n) + ".rgb").c_str(), "rb") : nullptr)
		{
			D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp; UINT64 bytes; device->GetCopyableFootprints(&size, 0, 1, 0, &fp, nullptr, nullptr, &bytes);
			auto &r = ours["half"]; auto &u = ups["half"];
			if (r == nullptr) { r = make(D3D12_HEAP_TYPE_DEFAULT, size, REST); u = make(D3D12_HEAP_TYPE_UPLOAD, buffer(bytes), D3D12_RESOURCE_STATE_GENERIC_READ); }
			std::vector<uint8_t> rgb(static_cast<size_t>(size.Width) * size.Height * 3);
			fread(rgb.data(), 1, rgb.size(), from); fclose(from);
			uint8_t *m; u->Map(0, nullptr, reinterpret_cast<void **>(&m));
			for (size_t y = 0; y < size.Height; y++) for (size_t x = 0; x < size.Width; x++) { uint8_t *o = m + y * fp.Footprint.RowPitch + 4 * x; memcpy(o, &rgb[(y * size.Width + x) * 3], 3); o[3] = 255; }
			u->Unmap(0, nullptr);
			change(r.Get(), REST, D3D12_RESOURCE_STATE_COPY_DEST); D3D12_TEXTURE_COPY_LOCATION s = {}, o = {}; s.pResource = u.Get(); s.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; s.PlacedFootprint = fp; o.pResource = r.Get(); list->CopyTextureRegion(&o, 0, 0, 0, &s, nullptr); change(r.Get(), D3D12_RESOURCE_STATE_COPY_DEST, REST);
			half = r.Get();
			float half_aimed[16]; const double none[3] = {};
			if (fsr_half)
			{
				const char *const which = std::getenv("HALF_TO"); const bool mine = which && *which == '1', before = which && *which == '0';
				const std::string g = before ? std::to_string(frames[n - 1]) + ".0." : f;
				const std::string back = std::to_string(frames[n - 1]) + ".0."; floats(mine || before ? g + "view" : back + "midview", half_aimed);
				const std::vector<double> &at = num[mine || before ? g + "pos" : back + "midpos"];
				double off[3]; for (int j = 0; j < 3; j++) off[j] = at[j] - mid_at[j];
				// (2: this frame's turn around the thing followed, where that is halfway: as in play. The car is to lie as in this frame.)
				if (which && *which == '2')
				{
					floats(f + "view", half_aimed);
					for (int j = 0; j < 3; j++) { off[j] = 0; if (!fr.firstPerson) for (int k = 0; k < 3; k++) off[j] += arm[k] * (view[4 * j + k] - half_view[4 * j + k]); }
				}
				camera(0, half_view, clip, half_aimed, clip, off);
			}
			else { floats(f + "halfaimed", half_aimed); camera(0, half_view, clip, half_aimed, clip, none); }
		}
		send();
		// (The card slows down while files are read. It is given work until it is at its full clock, or runs cannot be compared.)
		if (passes > 1 && step > 0 && warp.ready()) for (int i = 0; i < 30; i++) { RealWarp::Picture busy; busy.output = shown[0].Get(); busy.cameras = cameras->GetGPUVirtualAddress(); busy.scene = scene; busy.layer = layer; busy.motion = motion; busy.ahead = -0.5f; busy.moved = true; warp.clock = nullptr; warp.make(list.Get(), busy); }
		list->EndQuery(times.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0);
		if (!late && passes > 1) { warp.clock = passes_heap.Get(); warp.ticks = 1; warp.ticked.clear(); list->EndQuery(warp.clock, D3D12_QUERY_TYPE_TIMESTAMP, 0); }
		fr.cut = n == 0 && step != 0;
		if (!warp.prepare(list.Get(), fr)) { printf("FAIL prepare\n"); return 1; }
		// (As the add-on does it: in a list of its own. Buffers fall back to their common state between the two.)
		if (GetEnvironmentVariableA("APART", nullptr, 0)) send();
		list->EndQuery(times.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 1);
		for (int p = 0; p < (has_next ? 3 : 2); p++)
		{
			RealWarp::Picture pic; pic.output = shown[p].Get(); pic.cameras = cameras->GetGPUVirtualAddress() + 256 * p; pic.scene = scene; pic.layer = p < 2 ? layer : nullptr; pic.motion = motion; pic.ahead = p == 0 ? -0.5f : 0.0f; /* as the add-on does it: what moves by itself is on its way, then there */ pic.moved = p != 1 || !fr.firstPerson; pic.drawOut = p < 2;
			if (late)
			{
				if (!layer) return 3;
				if (GetEnvironmentVariableA("IDENTITY", nullptr, 0)) camera(p, view, clip, view, clip, last);
				float to_hud[32]; Latewarp::buildMatrixBuffer(to_hud, view, clip, hud, clip);
				LateScene::Picture it; it.scene = it.base = scene; it.ui = layer; it.depth = depth; it.output = pic.output; it.held = warp.held(); it.carried = warp.carried(); it.facts = warp.facts();
				it.goes = warp.seen_before() ? warp.goes() : nullptr; it.known = warp.known(); it.look = warp.look(); it.clip = clip; it.toHud = to_hud; it.drive = (!fr.firstPerson || std::getenv("OUTSIDE")) && std::getenv("DRIVE_ARC") != nullptr; it.orbit = fr.firstPerson && !std::getenv("OUTSIDE") ? 0.0f : static_cast<float>(-arm[2]);
				if (half && p == 0) { it.scene = half; it.part = 0.5f; it.goes = nullptr; Latewarp::buildMatrixBuffer(to_hud, half_view, clip, hud, clip); }
				if (GetEnvironmentVariableA("PART", nullptr, 0)) it.part = p == 0 ? 0.5f : 0.0f; // (as in play: the first picture is frame generation's)
				// (As the add-on does it: the game's own frames that are kept; its newest one too, for a picture before it.)
				{
					const float *const its = half && p == 0 ? half_view : view;
					double at[3]; for (int k = 0; k < 3; k++) at[k] = fsr_half && p == 0 ? mid_at[k] : half && p == 0 && n > 0 ? 0.5 * (pos[k] + num[std::to_string(frames[n - 1]) + ".0.pos"][k]) : pos[k];
					RealWarp::Kept k;
					for (uint32_t i = half && p == 0 ? 0 : 1; it.count < 5 && warp.kept(i, k); i++)
					{
						if (GetEnvironmentVariableA("ALONE", nullptr, 0)) break;
						if (k.behind < 2) continue;
						LateScene::Other &o = it.others[it.count++]; o.scene = k.scene; o.depth = k.depth; o.held = k.held;
						float from[16], both[32]; memcpy(from, its, 64);
						for (int c = 0; c < 3; c++) { double s = 0; for (int j = 0; j < 3; j++) s += (at[j] - k.place[j]) * its[4 * j + c]; from[12 + c] = static_cast<float>(its[12 + c] - s); }
						Latewarp::buildMatrixBuffer(both, from, clip, k.view, k.clip); memcpy(o.to, both, 64);
					}
				}
#ifndef OLD_SCENE
				if (it.orbit > 0)
				{
					// (As the add-on does it. Given the halves of FSR itself: build/h.)
					it.motion = motion; it.motionScale[0] = fr.motionScale[0]; it.motionScale[1] = fr.motionScale[1];
					RealWarp::Kept now, then;
					if (warp.kept(0, now) && warp.kept(1, then))
						LateScene::between(it, now.view, now.clip, now.place, then.view, then.clip, then.place, half && p == 0 ? half_view : view, clip, half && p == 0 ? mid_at : pos.data(), follows);
				}
#endif
				if (!scenePass.draw(list.Get(), static_cast<UINT>(p), pic.cameras, it)) { printf("FAIL draw\n"); return 1; }
			}
			else if (!warp.make(list.Get(), pic)) { printf("FAIL make\n"); return 1; }
			list->EndQuery(times.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 2 + p);
		}
		if (!late && passes > 1) list->ResolveQueryData(passes_heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, warp.ticks, passes_told.Get(), 0);
		list->ResolveQueryData(times.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, 4, told.Get(), 0);
		send();
		const auto ms = [&](int a, int b) { return (ticks[b] - ticks[a]) * 1000.0 / rate; };
		printf("frame %d: prepared in %.2f ms, pictures %.2f and %.2f ms\n", frames[n], ms(0, 1), ms(1, 2), ms(2, 3));
		if (n > 1 && (passes == 1 || step >= frames.size())) { sum[0] += ms(0, 1); sum[1] += ms(1, 2); sum[2] += ms(2, 3); counted++; }
		if (passes > 1 && n > 1 && step >= frames.size()) { int makes = 0; for (size_t i = 0; i < warp.ticked.size(); i++) { by_pass[std::to_string(makes / 1) + "/" + std::to_string(warp.ticked[i])] += (pass_ticks[i + 1] - pass_ticks[i]) * 1000.0 / rate; if (warp.ticked[i] == RealWarp::LAST) makes++; } }
		if (files)
		{
			const std::string name = std::to_string(n);
			for (int p = 0; p < (has_next ? 3 : 2); p++) write(shown[p].Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, name + (p == 0 ? "a" : p == 1 ? "b" : "next") + ".raw");
			write(warp.held(), REST, name + "held.raw");
			write(warp.score(), REST, name + "score.raw");
			if (warp.goes() != nullptr) write(warp.goes(), REST, name + "goes.raw");
		}
	}
	if (counted) printf("together %.2f ms a frame (%.2f + %.2f + %.2f)\n", (sum[0] + sum[1] + sum[2]) / counted, sum[0] / counted, sum[1] / counted, sum[2] / counted);
	for (const auto &one : by_pass) printf("  picture/pass %s: %.3f ms\n", one.first.c_str(), one.second / counted);
	return 0;
}
