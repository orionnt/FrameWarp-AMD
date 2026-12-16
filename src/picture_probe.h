#pragma once
// Is the picture being presented the game's own picture of one of its last frames? 1024 of its pixels are held against
// the same pixels of the copies kept of those frames; the answer comes back a present or two later.
#include <d3d12.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstdint>
#include <cstring>

class PictureProbe
{
public:
	static constexpr uint32_t FRAMES = 5, SLOTS = 16, GRID = 32;
	struct Answer
	{
		uint64_t serial = 0;
		uint32_t index[FRAMES] = {}, same[FRAMES] = {}; // (of 1024)
		int which = -1;                                // the frame it is the picture of; -1: none, or it cannot be told
	};
	// `device` and `queue`: not wrapped. `back` is in, and is put back to, the PRESENT state; `frames` are readable by shaders.
	bool ask(ID3D12Device *device, ID3D12CommandQueue *queue, ID3D12Resource *back, uint64_t serial, const uint32_t index[FRAMES], ID3D12Resource *const frames[FRAMES])
	{
		const D3D12_RESOURCE_DESC desc = back->GetDesc();
		if (!ready(device, desc))
			return false;
		Slot &slot = slots_[next_ % SLOTS];
		if (slot.asked)
			return false;
		for (uint32_t i = 0; i < FRAMES; i++)
		{
			const bool fits = frames[i] != nullptr && frames[i]->GetDesc().Width == desc.Width && frames[i]->GetDesc().Height == desc.Height;
			D3D12_SHADER_RESOURCE_VIEW_DESC none = {};
			none.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
			none.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
			none.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
			none.Texture2D.MipLevels = 1;
			slot.answer.index[i] = index[i];
			slot.have[i] = fits;
			slot.kept[i] = fits ? frames[i] : nullptr;
			device->CreateShaderResourceView(slot.kept[i].Get(), fits ? nullptr : &none, at(slot, 1 + i));
		}
		if (FAILED(slot.allocator->Reset()) || FAILED(list_->Reset(slot.allocator.Get(), pipeline_.Get())))
			return false;
		ID3D12GraphicsCommandList *list = list_.Get();
		D3D12_RESOURCE_BARRIER turn[2] = {change(back, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE),
			change(rows_.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST)};
		list->ResourceBarrier(2, turn);
		for (uint32_t y = 0; y < GRID; y++)
		{
			D3D12_TEXTURE_COPY_LOCATION from = {}, to = {};
			from.pResource = back;
			to.pResource = rows_.Get();
			const UINT row = static_cast<UINT>((2 * y + 1) * desc.Height / (2 * GRID));
			const D3D12_BOX box = {0, row, 0, static_cast<UINT>(desc.Width), row + 1, 1};
			list->CopyTextureRegion(&to, 0, y, 0, &from, &box);
		}
		turn[0] = change(back, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT);
		turn[1] = change(rows_.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
		list->ResourceBarrier(2, turn);
		ID3D12DescriptorHeap *heaps[] = {slot.heap.Get()};
		list->SetDescriptorHeaps(1, heaps);
		list->SetComputeRootSignature(signature_.Get());
		list->SetComputeRootDescriptorTable(0, slot.heap->GetGPUDescriptorHandleForHeapStart());
		list->SetComputeRootUnorderedAccessView(1, counts_->GetGPUVirtualAddress());
		const uint32_t size[2] = {static_cast<uint32_t>(desc.Width), desc.Height};
		list->SetComputeRoot32BitConstants(2, 2, size, 0);
		list->Dispatch(1, 1, 1);
		D3D12_RESOURCE_BARRIER read = change(counts_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
		list->ResourceBarrier(1, &read);
		list->CopyBufferRegion(back_to_us_.Get(), 64ull * (next_ % SLOTS), counts_.Get(), 0, 4 * FRAMES);
		read = change(counts_.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
		list->ResourceBarrier(1, &read);
		if (FAILED(list->Close()))
			return false;
		ID3D12CommandList *lists[] = {list};
		queue->ExecuteCommandLists(1, lists);
		queue->Signal(fence_.Get(), ++next_);
		slot.done = next_;
		slot.answer.serial = serial;
		slot.asked = true;
		return true;
	}
	// The next answer that has come, in order.
	bool answered(Answer &out)
	{
		if (read_ == next_ || fence_ == nullptr)
			return false;
		Slot &slot = slots_[read_ % SLOTS];
		if (fence_->GetCompletedValue() < slot.done)
			return false;
		out = slot.answer;
		const uint32_t *counts = map_ + 16 * (read_ % SLOTS);
		uint32_t best = 0, second = 0;
		out.which = -1;
		for (uint32_t i = 0; i < FRAMES; i++)
		{
			out.same[i] = slot.have[i] ? counts[i] : 0;
			if (out.same[i] > best)
			{
				second = best;
				best = out.same[i];
				out.which = static_cast<int>(i);
			}
			else
				second = out.same[i] > second ? out.same[i] : second;
			slot.kept[i].Reset();
		}
		// (Nearly all of it, and much less of any other: while nothing moves they are all alike, and nothing is told.)
		if (best < 870 || second + 150 > best)
			out.which = -1;
		slot.asked = false;
		read_++;
		return true;
	}

private:
	template <typename T> using Com = Microsoft::WRL::ComPtr<T>;
	struct Slot
	{
		Com<ID3D12CommandAllocator> allocator;
		Com<ID3D12DescriptorHeap> heap;
		Com<ID3D12Resource> kept[FRAMES]; // (not let go of before the card has read them)
		bool have[FRAMES] = {}, asked = false;
		uint64_t done = 0;
		Answer answer;
	};
	static D3D12_RESOURCE_BARRIER change(ID3D12Resource *what, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
	{
		D3D12_RESOURCE_BARRIER one = {};
		one.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
		one.Transition = {what, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
		return one;
	}
	D3D12_CPU_DESCRIPTOR_HANDLE at(const Slot &slot, uint32_t place) const
	{
		D3D12_CPU_DESCRIPTOR_HANDLE handle = slot.heap->GetCPUDescriptorHandleForHeapStart();
		handle.ptr += static_cast<size_t>(place) * step_;
		return handle;
	}
	static Com<ID3D12Resource> make(ID3D12Device *device, D3D12_HEAP_TYPE type, const D3D12_RESOURCE_DESC &desc, D3D12_RESOURCE_STATES state)
	{
		D3D12_HEAP_PROPERTIES heap = {};
		heap.Type = type;
		Com<ID3D12Resource> one;
		device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&one));
		return one;
	}
	bool ready(ID3D12Device *device, const D3D12_RESOURCE_DESC &back)
	{
		if (failed_)
			return false;
		if (pipeline_ == nullptr)
		{
			failed_ = true;
			static const char source[] =
				"Texture2D<float4> rows : register(t0); Texture2D<float4> frames[5] : register(t1); RWByteAddressBuffer counts : register(u0);\n"
				"cbuffer how : register(b0) { uint2 size; };\n"
				"groupshared uint same[5];\n"
				"[numthreads(32, 32, 1)] void main(uint3 id : SV_DispatchThreadID, uint i : SV_GroupIndex)\n"
				"{\n"
				"	if (i < 5) same[i] = 0;\n"
				"	GroupMemoryBarrierWithGroupSync();\n"
				"	uint2 at = (2 * id.xy + 1) * size / 64;\n"
				"	float3 now = rows[uint2(at.x, id.y)].rgb;\n"
				"	[unroll] for (uint k = 0; k < 5; k++)\n"
				"	{\n"
				"		float3 off = abs(now - frames[k][at].rgb);\n"
				"		if (max(off.r, max(off.g, off.b)) < 0.0065) InterlockedAdd(same[k], 1);\n"
				"	}\n"
				"	GroupMemoryBarrierWithGroupSync();\n"
				"	if (i < 5) counts.Store(i * 4, same[i]);\n"
				"}\n";
			Com<ID3DBlob> code, errors, blob;
			if (FAILED(D3DCompile(source, sizeof(source) - 1, "probe", nullptr, nullptr, "main", "cs_5_0", 0, 0, &code, &errors)))
				return false;
			D3D12_DESCRIPTOR_RANGE range = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1 + FRAMES, 0, 0, 0};
			D3D12_ROOT_PARAMETER root[3] = {};
			root[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
			root[0].DescriptorTable = {1, &range};
			root[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
			root[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
			root[2].Constants = {0, 0, 2};
			const D3D12_ROOT_SIGNATURE_DESC how = {3, root, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
			if (FAILED(D3D12SerializeRootSignature(&how, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors)) ||
				FAILED(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&signature_))))
				return false;
			D3D12_COMPUTE_PIPELINE_STATE_DESC pipe = {};
			pipe.pRootSignature = signature_.Get();
			pipe.CS = {code->GetBufferPointer(), code->GetBufferSize()};
			step_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
			if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_))))
				return false;
			for (Slot &slot : slots_)
			{
				const D3D12_DESCRIPTOR_HEAP_DESC heap = {D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1 + FRAMES, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
				if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&slot.allocator))) ||
					FAILED(device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&slot.heap))))
					return false;
			}
			if (FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, slots_[0].allocator.Get(), nullptr, IID_PPV_ARGS(&list_))))
				return false;
			list_->Close();
			D3D12_RESOURCE_DESC buffer = {};
			buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
			buffer.Width = 64ull * SLOTS;
			buffer.Height = buffer.DepthOrArraySize = buffer.MipLevels = 1;
			buffer.SampleDesc.Count = 1;
			buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
			back_to_us_ = make(device, D3D12_HEAP_TYPE_READBACK, buffer, D3D12_RESOURCE_STATE_COPY_DEST);
			buffer.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
			counts_ = make(device, D3D12_HEAP_TYPE_DEFAULT, buffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
			if (back_to_us_ == nullptr || counts_ == nullptr || FAILED(back_to_us_->Map(0, nullptr, reinterpret_cast<void **>(&map_))) ||
				FAILED(device->CreateComputePipelineState(&pipe, IID_PPV_ARGS(&pipeline_))))
				return false;
			failed_ = false;
		}
		if (rows_ == nullptr || width_ != back.Width || format_ != back.Format)
		{
			// (Not while the card may still be at the old one.)
			if (read_ != next_)
				return false;
			D3D12_RESOURCE_DESC rows = back;
			rows.Height = GRID;
			rows.Alignment = 0;
			rows.Flags = D3D12_RESOURCE_FLAG_NONE;
			rows.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
			rows_ = make(device, D3D12_HEAP_TYPE_DEFAULT, rows, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
			width_ = back.Width;
			format_ = back.Format;
			if (rows_ == nullptr)
			{
				failed_ = true;
				return false;
			}
			for (Slot &slot : slots_)
				device->CreateShaderResourceView(rows_.Get(), nullptr, at(slot, 0));
		}
		return true;
	}
	Com<ID3D12PipelineState> pipeline_;
	Com<ID3D12RootSignature> signature_;
	Com<ID3D12GraphicsCommandList> list_;
	Com<ID3D12Fence> fence_;
	Com<ID3D12Resource> rows_, counts_, back_to_us_;
	uint32_t *map_ = nullptr;
	Slot slots_[SLOTS];
	uint64_t next_ = 0, read_ = 0, width_ = 0;
	DXGI_FORMAT format_ = DXGI_FORMAT_UNKNOWN;
	uint32_t step_ = 0;
	bool failed_ = false;
};
