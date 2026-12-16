// The overlay kept apart (src/overlay_keep.h), run as the add-on runs it, and the learnt turn scale (src/look_gain.h).
#include "../src/overlay_keep.h"
#include "../src/look_gain.h"
#include <dxgi1_4.h>
#include <cstdio>
#include <cstdlib>
#include <vector>
using Microsoft::WRL::ComPtr;
static int failed = 0;
static void expect(bool ok, const char *what) { printf("  %s: %s\n", ok ? "PASS" : "FAIL", what); failed += !ok; }
#define OK(x) do { if (FAILED(x)) { printf("failed: %s\n", #x); exit(2); } } while (0)
static const uint32_t W = 3840, H = 2160;
using Px = std::vector<uint32_t>;
static ComPtr<ID3D12Device> dev; static ComPtr<ID3D12CommandQueue> queue; static ComPtr<ID3D12CommandAllocator> alloc; static ComPtr<ID3D12GraphicsCommandList> list; static ComPtr<ID3D12Fence> fence; static UINT64 n = 0;
static void run() { OK(list->Close()); ID3D12CommandList *l[] = {list.Get()}; queue->ExecuteCommandLists(1, l); queue->Signal(fence.Get(), ++n); HANDLE e = CreateEventW(nullptr, 0, 0, nullptr); fence->SetEventOnCompletion(n, e); WaitForSingleObject(e, INFINITE); CloseHandle(e); OK(alloc->Reset()); OK(list->Reset(alloc.Get(), nullptr)); }
static ComPtr<ID3D12Resource> buffer(D3D12_HEAP_TYPE t) { D3D12_HEAP_PROPERTIES h = {t}; D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = UINT64(W) * H * 4; d.Height = d.DepthOrArraySize = d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; ComPtr<ID3D12Resource> r; OK(dev->CreateCommittedResource(&h, D3D12_HEAP_FLAG_NONE, &d, t == D3D12_HEAP_TYPE_UPLOAD ? D3D12_RESOURCE_STATE_GENERIC_READ : D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&r))); return r; }
static ComPtr<ID3D12Resource> texture(D3D12_RESOURCE_STATES s) { D3D12_HEAP_PROPERTIES h = {D3D12_HEAP_TYPE_DEFAULT}; D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = W; d.Height = H; d.DepthOrArraySize = d.MipLevels = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1; ComPtr<ID3D12Resource> r; OK(dev->CreateCommittedResource(&h, D3D12_HEAP_FLAG_NONE, &d, s, nullptr, IID_PPV_ARGS(&r))); return r; }
static void bar(ID3D12Resource *r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) { D3D12_RESOURCE_BARRIER x = {}; x.Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, a, b}; list->ResourceBarrier(1, &x); }
static D3D12_TEXTURE_COPY_LOCATION flat(ID3D12Resource *r) { D3D12_TEXTURE_COPY_LOCATION l = {r, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT}; l.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, W, H, 1, W * 4}; return l; }
static ComPtr<ID3D12Resource> up, down;
static void fill(ID3D12Resource *t, D3D12_RESOURCE_STATES s, const Px &p) { void *m; OK(up->Map(0, nullptr, &m)); memcpy(m, p.data(), p.size() * 4); up->Unmap(0, nullptr); bar(t, s, D3D12_RESOURCE_STATE_COPY_DEST); D3D12_TEXTURE_COPY_LOCATION to = {t, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX}, from = flat(up.Get()); list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr); bar(t, D3D12_RESOURCE_STATE_COPY_DEST, s); run(); }
static Px fetch(ID3D12Resource *t) { bar(t, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE); D3D12_TEXTURE_COPY_LOCATION from = {t, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX}, to = flat(down.Get()); list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr); bar(t, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT); run(); void *m; OK(down->Map(0, nullptr, &m)); Px p(size_t(W) * H); memcpy(p.data(), m, p.size() * 4); down->Unmap(0, nullptr); return p; }
static Px world(int shift) { Px p(size_t(W) * H); for (uint32_t y = 0; y < H; y++) for (uint32_t x = 0; x < W; x++) { const uint32_t u = x + shift; p[size_t(y) * W + x] = (u * 7 / 3 & 255) | (y * 5 & 255) << 8 | ((u / 40 + y / 40) % 2 * 120 + 40) << 16 | 255u << 24; } return p; }
static bool in_menu(uint32_t x, uint32_t y) { return x >= 1200 && x < 2500 && y >= 300 && y < 1700; }
static Px with_menu(Px p) { for (uint32_t y = 300; y < 1700; y++) for (uint32_t x = 1200; x < 2500; x++) { uint32_t &v = p[size_t(y) * W + x]; const bool text = (x / 9 + y / 14 * 3) % 5 == 0; v = text ? 0xFFEEEEEEu : ((v >> 3 & 0x1F1F1F) + 0x141010) | 255u << 24; } return p; }
int main()
{
	ComPtr<ID3D12Debug> debug; const bool checked = SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))); if (checked) debug->EnableDebugLayer();
	OK(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&dev))); D3D12_COMMAND_QUEUE_DESC q = {}; OK(dev->CreateCommandQueue(&q, IID_PPV_ARGS(&queue))); OK(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc))); OK(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&list))); OK(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
	up = buffer(D3D12_HEAP_TYPE_UPLOAD); down = buffer(D3D12_HEAP_TYPE_READBACK); auto back = texture(D3D12_RESOURCE_STATE_PRESENT), scene = texture(D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
	OverlayKeep keep; const auto differ = [](const Px &a, const Px &b) { uint64_t d = 0; for (size_t i = 0; i < a.size(); i++) for (int j = 0; j < 24; j += 8) if (abs(int(a[i] >> j & 255) - int(b[i] >> j & 255)) > 1) { d++; break; } return d; };
	const Px one = world(0), half = world(12), two = world(24);
	// No overlay: nothing is touched.
	fill(scene.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, one); fill(back.Get(), D3D12_RESOURCE_STATE_PRESENT, one); bool any = false;
	for (int i = 0; i < 20; i++) { any |= keep.take_off(dev.Get(), queue.Get(), back.Get(), scene.Get(), i & 1); run(); }
	expect(!any && differ(fetch(back.Get()), one) == 0, "with nothing drawn over it the picture is left alone");
	// The menu is opened.
	int until = 0; for (; until < 40 && !keep.active(); until++) { fill(back.Get(), D3D12_RESOURCE_STATE_PRESENT, with_menu(one)); if (keep.take_off(dev.Get(), queue.Get(), back.Get(), scene.Get(), true)) keep.lay_on(dev.Get(), queue.Get(), back.Get(), scene.Get()); run(); }
	printf("  seen after %d of the game's frames, %u pixels\n", until, keep.pixels()); expect(keep.active() && until <= 10, "the menu is seen");
	fill(back.Get(), D3D12_RESOURCE_STATE_PRESENT, with_menu(one)); expect(keep.take_off(dev.Get(), queue.Get(), back.Get(), scene.Get(), true), "it is taken off"); run();
	expect(differ(fetch(back.Get()), one) == 0, "and the game's picture is under it, whole");
	// (The warp turns the world; then the menu is laid on.)
	fill(back.Get(), D3D12_RESOURCE_STATE_PRESENT, two); keep.lay_on(dev.Get(), queue.Get(), back.Get(), scene.Get()); run(); Px got = fetch(back.Get()), menu = with_menu(one); uint64_t in = 0, outside = 0;
	for (uint32_t y = 0; y < H; y++) for (uint32_t x = 0; x < W; x++) { const size_t i = size_t(y) * W + x; const uint32_t v = in_menu(x, y) ? menu[i] : two[i]; bool bad = false; for (int j = 0; j < 24; j += 8) bad |= abs(int(got[i] >> j & 255) - int(v >> j & 255)) > 3; (in_menu(x, y) ? in : outside) += bad; }
	printf("  after the warp: %llu wrong pixels in the menu, %llu around it\n", in, outside); expect(in < 200 && outside == 0, "the menu stands where it was and the world moves around it");
	// A picture frame generation made, with a smeared menu.
	fill(scene.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, two); Px smeared = with_menu(half); for (uint32_t y = 300; y < 1700; y += 3) for (uint32_t x = 1197; x < 2503; x++) smeared[size_t(y) * W + x] = 0xFF808080u;
	fill(back.Get(), D3D12_RESOURCE_STATE_PRESENT, smeared); expect(keep.take_off(dev.Get(), queue.Get(), back.Get(), scene.Get(), false), "on a generated picture too"); run(); got = fetch(back.Get()); uint64_t left = 0; for (uint32_t y = 290; y < 1710; y++) for (uint32_t x = 1190; x < 2510; x++) { const uint32_t v = got[size_t(y) * W + x]; left += v == 0xFFEEEEEEu || v == 0xFF808080u; }
	expect(left < 50, "nothing of it is left for the warp to drag along"); keep.lay_on(dev.Get(), queue.Get(), back.Get(), scene.Get()); run(); got = fetch(back.Get()); in = 0; for (uint32_t y = 300; y < 1700; y++) for (uint32_t x = 1200; x < 2500; x++) { const size_t i = size_t(y) * W + x; for (int j = 0; j < 24; j += 8) if (abs(int(got[i] >> j & 255) - int(menu[i] >> j & 255)) > 3) { in++; break; } } expect(in < 200, "and it is whole again on it");
	// Closed again.
	fill(scene.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, one); for (until = 0; until < 20 && keep.active(); until++) { fill(back.Get(), D3D12_RESOURCE_STATE_PRESENT, one); if (keep.take_off(dev.Get(), queue.Get(), back.Get(), scene.Get(), true)) keep.lay_on(dev.Get(), queue.Get(), back.Get(), scene.Get()); run(); }
	expect(!keep.active() && differ(fetch(back.Get()), one) == 0, "closed, it is gone");
	// Another picture altogether (the order mistaken): not an overlay.
	fill(scene.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, Px(size_t(W) * H, 0xFF000000u)); Px bright(size_t(W) * H, 0xFF909090u); fill(back.Get(), D3D12_RESOURCE_STATE_PRESENT, bright); for (int i = 0; i < 20; i++) { if (keep.take_off(dev.Get(), queue.Get(), back.Get(), scene.Get(), true)) keep.lay_on(dev.Get(), queue.Get(), back.Get(), scene.Get()); run(); } expect(differ(fetch(back.Get()), bright) == 0, "another picture altogether is not taken for an overlay");
	{ look_gain::Gain g; const double step = 0.0873; // (5 degrees)
		expect(g.of(2, 0) == 0.6 && g.of(0, 0) == 1, "behind a car 0.6 from the start, on foot all"); int changed = 0;
		for (int i = 0; i < 40; i++) changed += g.saw(2, 0, step * (i % 5 - 2.5), step * (i % 5 - 2.5) * 0.6); expect(changed == 0 && g.of(2, 0) == 0.6, "0.6 stays 0.6");
		for (int i = 0; i < 12; i++) g.saw(1, 0, step, step * 0.75); expect(fabs(g.of(1, 0) - 0.75) < 1e-9, "another scale is learnt in some ten frames");
		for (int i = 0; i < 60; i++) g.saw(0, 1, step, step * (0.4 + (i * 37 % 60) * 0.01)); expect(g.of(0, 1) == 1, "a view that stops at its highest, or sways, is not taken for a scale"); }
	ComPtr<ID3D12InfoQueue> info; if (checked && SUCCEEDED(dev.As(&info))) { uint64_t bad = 0; for (UINT64 i = 0; i < info->GetNumStoredMessages(); i++) { SIZE_T len = 0; info->GetMessage(i, nullptr, &len); std::vector<char> m(len); auto *msg = reinterpret_cast<D3D12_MESSAGE *>(m.data()); info->GetMessage(i, msg, &len); if (msg->Severity <= D3D12_MESSAGE_SEVERITY_ERROR) { if (bad++ < 5) printf("  d3d: %s\n", msg->pDescription); } } expect(bad == 0, "Direct3D has nothing to complain of"); } else printf("  (Direct3D's own checks are not installed here: not checked)\n");
	printf(failed ? "%d FAILED\n" : "ALL PASSED\n", failed); return failed != 0;
}
