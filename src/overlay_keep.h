#pragma once
// What others draw over the game's finished picture before frame generation and the warp see it: OptiScaler's menu and
// its frame counter. It is no part of the world. The game's picture as the game left it is known (`scene`), so what
// differs from it in the game's own picture is such an overlay: it is taken off before the warp and laid on after it,
// where it was. On the pictures frame generation makes, the overlay of the game's picture before it is used.
#include <d3d12.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstdint>
#include <cstring>
#include <memory>

class OverlayKeep
{
public:
	// All of `back` is in, and is put back to, the PRESENT state. `device` and `queue`: not wrapped, or lists of the same kind.
	// `own`: this is the game's own picture of the frame `scene` is of. True: there is an overlay, call `lay_on` after the warp.
	bool take_off(ID3D12Device *device, ID3D12CommandQueue *queue, ID3D12Resource *back, ID3D12Resource *scene, bool own)
	{
		pending_ = false;
		const D3D12_RESOURCE_DESC desc = back->GetDesc();
		if (scene == nullptr || scene->GetDesc().Width != desc.Width || scene->GetDesc().Height != desc.Height || !ready(device, desc))
			return false;
		read_back();
		// (Looked for at every eighth of the game's pictures while there is none.)
		const bool look = own && (active_ || looked_++ % 8 == 0);
		if (!look && !active_)
			return false;
		ID3D12GraphicsCommandList *const list = begin(back, scene);
		if (list == nullptr)
			return false;
		copy_in(list, back);
		if (look)
		{
			list->SetPipelineState(clear_.Get());
			list->Dispatch(1, 1, 1);
			D3D12_RESOURCE_BARRIER done = {};
			done.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
			list->ResourceBarrier(1, &done);
			list->SetPipelineState(find_.Get());
			groups(list, desc);
			list->ResourceBarrier(1, &done);
			D3D12_RESOURCE_BARRIER turn = change(count_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
			list->ResourceBarrier(1, &turn);
			list->CopyBufferRegion(back_to_us_.Get(), 4ull * at_, count_.Get(), 0, 4);
			turn = change(count_.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
			list->ResourceBarrier(1, &turn);
			slots_[at_].counted = true;
		}
		if (active_)
		{
			list->SetPipelineState(off_.Get());
			groups(list, desc);
			copy_out(list, back);
		}
		pending_ = send(queue) && active_;
		return pending_;
	}
	void lay_on(ID3D12Device *device, ID3D12CommandQueue *queue, ID3D12Resource *back, ID3D12Resource *scene)
	{
		if (!pending_ || !ready(device, back->GetDesc()))
			return;
		pending_ = false;
		ID3D12GraphicsCommandList *const list = begin(back, scene);
		if (list == nullptr)
			return;
		copy_in(list, back);
		list->SetPipelineState(on_.Get());
		groups(list, back->GetDesc());
		copy_out(list, back);
		send(queue);
	}
	bool active() const { return active_; }
	uint32_t pixels() const { return pixels_; }

private:
	template <typename T> using Com = Microsoft::WRL::ComPtr<T>;
	static constexpr uint32_t SLOTS = 16, VIEWS = 4;
	static constexpr D3D12_RESOURCE_STATES READ = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
	struct Slot
	{
		Com<ID3D12CommandAllocator> allocator;
		Com<ID3D12Resource> scene; // (not let go of before the card has read it)
		uint64_t done = 0;
		bool counted = false;
	};
	static D3D12_RESOURCE_BARRIER change(ID3D12Resource *what, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
	{
		D3D12_RESOURCE_BARRIER one = {};
		one.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
		one.Transition = {what, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
		return one;
	}
	static void groups(ID3D12GraphicsCommandList *list, const D3D12_RESOURCE_DESC &desc)
	{
		list->Dispatch(static_cast<UINT>((desc.Width + 7) / 8), (desc.Height + 7) / 8, 1);
	}
	void copy_in(ID3D12GraphicsCommandList *list, ID3D12Resource *back)
	{
		D3D12_RESOURCE_BARRIER turn[2] = {change(back, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE), change(in_.Get(), READ, D3D12_RESOURCE_STATE_COPY_DEST)};
		list->ResourceBarrier(2, turn);
		list->CopyResource(in_.Get(), back);
		turn[0] = change(back, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT);
		turn[1] = change(in_.Get(), D3D12_RESOURCE_STATE_COPY_DEST, READ);
		list->ResourceBarrier(2, turn);
	}
	void copy_out(ID3D12GraphicsCommandList *list, ID3D12Resource *back)
	{
		D3D12_RESOURCE_BARRIER turn[2] = {change(back, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_DEST),
			change(out_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE)};
		list->ResourceBarrier(2, turn);
		list->CopyResource(back, out_.Get());
		turn[0] = change(back, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PRESENT);
		turn[1] = change(out_.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
		list->ResourceBarrier(2, turn);
	}
	void read_back()
	{
		for (uint32_t i = 0; i < SLOTS; i++)
		{
			Slot &slot = slots_[(at_ + i) % SLOTS]; // (oldest first)
			if (!slot.counted || fence_->GetCompletedValue() < slot.done)
				continue;
			slot.counted = false;
			pixels_ = map_[(at_ + i) % SLOTS];
			// (Nearly all of it: that is another picture and not an overlay.)
			const bool some = pixels_ >= 24 && pixels_ < most_;
			none_ = some ? 0 : none_ + 1;
			active_ = some || (active_ && none_ < 3);
		}
	}
	ID3D12GraphicsCommandList *begin(ID3D12Resource *, ID3D12Resource *scene)
	{
		Slot &slot = slots_[at_];
		if (fence_->GetCompletedValue() < slot.done)
			return nullptr; // (The card is that far behind: not now.)
		slot.counted = false;
		slot.scene = scene;
		if (FAILED(slot.allocator->Reset()) || FAILED(list_->Reset(slot.allocator.Get(), nullptr)))
			return nullptr;
		D3D12_CPU_DESCRIPTOR_HANDLE view = heap_->GetCPUDescriptorHandleForHeapStart();
		view.ptr += static_cast<size_t>(at_) * VIEWS * step_;
		device_->CreateShaderResourceView(in_.Get(), nullptr, view);
		view.ptr += step_;
		device_->CreateShaderResourceView(scene, nullptr, view);
		view.ptr += step_;
		device_->CreateUnorderedAccessView(out_.Get(), nullptr, nullptr, view);
		view.ptr += step_;
		device_->CreateUnorderedAccessView(kept_.Get(), nullptr, nullptr, view);
		ID3D12DescriptorHeap *heaps[] = {heap_.Get()};
		list_->SetDescriptorHeaps(1, heaps);
		list_->SetComputeRootSignature(signature_.Get());
		D3D12_GPU_DESCRIPTOR_HANDLE table = heap_->GetGPUDescriptorHandleForHeapStart();
		table.ptr += static_cast<uint64_t>(at_) * VIEWS * step_;
		list_->SetComputeRootDescriptorTable(0, table);
		list_->SetComputeRootUnorderedAccessView(1, count_->GetGPUVirtualAddress());
		const uint32_t size[4] = {static_cast<uint32_t>(width_), height_, most_, 0};
		list_->SetComputeRoot32BitConstants(2, 4, size, 0);
		return list_.Get();
	}
	bool send(ID3D12CommandQueue *queue)
	{
		Slot &slot = slots_[at_];
		if (FAILED(list_->Close()))
		{
			slot.counted = false;
			return false;
		}
		ID3D12CommandList *lists[] = {list_.Get()};
		queue->ExecuteCommandLists(1, lists);
		queue->Signal(fence_.Get(), ++sent_);
		slot.done = sent_;
		at_ = (at_ + 1) % SLOTS;
		return true;
	}
	Com<ID3D12Resource> make(D3D12_HEAP_TYPE type, const D3D12_RESOURCE_DESC &desc, D3D12_RESOURCE_STATES state)
	{
		D3D12_HEAP_PROPERTIES heap = {};
		heap.Type = type;
		Com<ID3D12Resource> one;
		device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&one));
		return one;
	}
	bool ready(ID3D12Device *device, const D3D12_RESOURCE_DESC &back)
	{
		if (failed_)
			return false;
		if (back.Format != DXGI_FORMAT_R8G8B8A8_UNORM && back.Format != DXGI_FORMAT_R10G10B10A2_UNORM)
			return false;
		if (list_ == nullptr)
		{
			failed_ = true;
			device_ = device;
			static const char source[] =
				"Texture2D<float4> now : register(t0); Texture2D<float4> scene : register(t1);\n"
				"RWTexture2D<float4> made : register(u0); RWTexture2D<uint> kept : register(u1); RWByteAddressBuffer count : register(u2);\n"
				"cbuffer how : register(b0) { uint2 size; uint most; uint unused; };\n"
				"[numthreads(1, 1, 1)] void clear() { count.Store(0, 0); }\n"
				"groupshared uint found;\n"
				"[numthreads(8, 8, 1)] void find(uint3 id : SV_DispatchThreadID, uint i : SV_GroupIndex)\n"
				"{\n"
				"	if (i == 0) found = 0;\n"
				"	GroupMemoryBarrierWithGroupSync();\n"
				"	if (all(id.xy < size))\n"
				"	{\n"
				"		float3 its = now[id.xy].rgb, off = abs(its - scene[id.xy].rgb);\n"
				"		bool over = max(off.r, max(off.g, off.b)) > 0.0085;\n"
				"		uint3 v = uint3(saturate(its) * 1023.0 + 0.5);\n"
				"		kept[id.xy] = over ? (v.r | v.g << 10 | v.b << 20 | 1u << 30) : 0;\n"
				"		if (over) InterlockedAdd(found, 1);\n"
				"	}\n"
				"	GroupMemoryBarrierWithGroupSync();\n"
				"	if (i == 0 && found > 0) { uint was; count.InterlockedAdd(0, found, was); }\n"
				"}\n"
				// (A little wider: frame generation draws the overlay's edge out by some pixels.)
				"bool near_it(int2 p)\n"
				"{\n"
				"	for (int i = 0; i < 9; i++)\n"
				"		if (kept[clamp(p + (int2(i % 3, i / 3) - 1) * 3, 0, int2(size) - 1)] >> 30) return true;\n"
				"	return false;\n"
				"}\n"
				"[numthreads(8, 8, 1)] void off(uint3 id : SV_DispatchThreadID)\n"
				"{\n"
				"	if (any(id.xy >= size)) return;\n"
				"	made[id.xy] = float4(count.Load(0) < most && near_it(id.xy) ? scene[id.xy].rgb : now[id.xy].rgb, 1.0);\n"
				"}\n"
				"[numthreads(8, 8, 1)] void on(uint3 id : SV_DispatchThreadID)\n"
				"{\n"
				"	if (any(id.xy >= size)) return;\n"
				"	uint v = kept[id.xy];\n"
				"	made[id.xy] = float4(count.Load(0) < most && (v >> 30) ? float3(v & 1023, v >> 10 & 1023, v >> 20 & 1023) / 1023.0 : now[id.xy].rgb, 1.0);\n"
				"}\n";
			D3D12_DESCRIPTOR_RANGE ranges[2] = {};
			ranges[0] = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 0, 0, 0};
			ranges[1] = {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 2, 0, 0, 2};
			D3D12_ROOT_PARAMETER root[3] = {};
			root[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
			root[0].DescriptorTable = {2, ranges};
			root[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
			root[1].Descriptor.ShaderRegister = 2;
			root[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
			root[2].Constants = {0, 0, 4};
			const D3D12_ROOT_SIGNATURE_DESC how = {3, root, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
			Com<ID3DBlob> blob, errors;
			if (FAILED(D3D12SerializeRootSignature(&how, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors)) ||
				FAILED(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&signature_))))
				return false;
			const char *const names[4] = {"clear", "find", "off", "on"};
			Com<ID3D12PipelineState> *const pipes[4] = {std::addressof(clear_), std::addressof(find_), std::addressof(off_), std::addressof(on_)};
			for (int i = 0; i < 4; i++)
			{
				Com<ID3DBlob> code;
				if (FAILED(D3DCompile(source, sizeof(source) - 1, "overlay", nullptr, nullptr, names[i], "cs_5_0", 0, 0, &code, &errors)))
				{
					if (errors != nullptr)
						OutputDebugStringA(static_cast<const char *>(errors->GetBufferPointer()));
					return false;
				}
				D3D12_COMPUTE_PIPELINE_STATE_DESC pipe = {};
				pipe.pRootSignature = signature_.Get();
				pipe.CS = {code->GetBufferPointer(), code->GetBufferSize()};
				if (FAILED(device->CreateComputePipelineState(&pipe, IID_PPV_ARGS(pipes[i]->GetAddressOf()))))
					return false;
			}
			step_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
			const D3D12_DESCRIPTOR_HEAP_DESC heap = {D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, VIEWS * SLOTS, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
			if (FAILED(device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&heap_))) || FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_))))
				return false;
			for (Slot &slot : slots_)
				if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&slot.allocator))))
					return false;
			D3D12_RESOURCE_DESC buffer = {};
			buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
			buffer.Width = 4 * SLOTS;
			buffer.Height = buffer.DepthOrArraySize = buffer.MipLevels = 1;
			buffer.SampleDesc.Count = 1;
			buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
			back_to_us_ = make(D3D12_HEAP_TYPE_READBACK, buffer, D3D12_RESOURCE_STATE_COPY_DEST);
			buffer.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
			count_ = make(D3D12_HEAP_TYPE_DEFAULT, buffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
			if (back_to_us_ == nullptr || count_ == nullptr || FAILED(back_to_us_->Map(0, nullptr, reinterpret_cast<void **>(&map_))))
				return false;
			Com<ID3D12GraphicsCommandList> list;
			if (FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, slots_[0].allocator.Get(), nullptr, IID_PPV_ARGS(&list))))
				return false;
			list->Close();
			list_ = list;
			failed_ = false;
		}
		if (in_ == nullptr || width_ != back.Width || height_ != back.Height || format_ != back.Format)
		{
			active_ = false;
			// (Not while the card may still be at the old ones.)
			if (fence_->GetCompletedValue() < sent_)
				return false;
			D3D12_RESOURCE_DESC one = back;
			one.Alignment = 0;
			one.MipLevels = 1;
			one.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
			one.Flags = D3D12_RESOURCE_FLAG_NONE;
			in_ = make(D3D12_HEAP_TYPE_DEFAULT, one, READ);
			one.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
			out_ = make(D3D12_HEAP_TYPE_DEFAULT, one, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
			one.Format = DXGI_FORMAT_R32_UINT;
			kept_ = make(D3D12_HEAP_TYPE_DEFAULT, one, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
			width_ = back.Width;
			height_ = back.Height;
			format_ = back.Format;
			most_ = static_cast<uint32_t>(width_ * height_ / 4 * 3);
			if (in_ == nullptr || out_ == nullptr || kept_ == nullptr)
			{
				failed_ = true;
				return false;
			}
		}
		return true;
	}
	Com<ID3D12Device> device_;
	Com<ID3D12RootSignature> signature_;
	Com<ID3D12PipelineState> clear_, find_, off_, on_;
	Com<ID3D12DescriptorHeap> heap_;
	Com<ID3D12GraphicsCommandList> list_;
	Com<ID3D12Fence> fence_;
	Com<ID3D12Resource> in_, out_, kept_, count_, back_to_us_;
	uint32_t *map_ = nullptr;
	Slot slots_[SLOTS];
	uint64_t sent_ = 0, width_ = 0;
	uint32_t at_ = 0, height_ = 0, step_ = 0, most_ = 0, pixels_ = 0, looked_ = 0, none_ = 0;
	DXGI_FORMAT format_ = DXGI_FORMAT_UNKNOWN;
	bool failed_ = false, active_ = false, pending_ = false;
};
