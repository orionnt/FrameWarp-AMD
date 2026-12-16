// The host's side of the warp without frame generation's pictures (see realwarp.h, realwarp.hlsl.h).
#include "realwarp.h"
#include "latewarp.h"
#include "realwarp.hlsl.h"
#include <d3dcompiler.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>

using Microsoft::WRL::ComPtr;

namespace
{
constexpr uint32_t GAP = 16; // (the shaders' Gap)
constexpr D3D12_RESOURCE_STATES READ = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, WRITE = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
DXGI_FORMAT seen_as(DXGI_FORMAT format)
{
	switch (format)
	{
	case DXGI_FORMAT_R8G8B8A8_TYPELESS: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return DXGI_FORMAT_R8G8B8A8_UNORM;
	case DXGI_FORMAT_B8G8R8A8_TYPELESS: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return DXGI_FORMAT_B8G8R8A8_UNORM;
	case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
	case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
	case DXGI_FORMAT_R32_TYPELESS: case DXGI_FORMAT_D32_FLOAT: return DXGI_FORMAT_R32_FLOAT;
	case DXGI_FORMAT_R24G8_TYPELESS: case DXGI_FORMAT_D24_UNORM_S8_UINT: return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
	case DXGI_FORMAT_R32G8X24_TYPELESS: case DXGI_FORMAT_D32_FLOAT_S8X24_UINT: return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
	case DXGI_FORMAT_R16_TYPELESS: case DXGI_FORMAT_D16_UNORM: return DXGI_FORMAT_R16_UNORM;
	case DXGI_FORMAT_R16G16_TYPELESS: return DXGI_FORMAT_R16G16_FLOAT;
	default: return format;
	}
}
// (The HUD's mix was measured on these; what a wider format holds, and so how it was mixed, is not known.)
bool eight_bits(DXGI_FORMAT format)
{
	format = seen_as(format);
	return format == DXGI_FORMAT_R8G8B8A8_UNORM || format == DXGI_FORMAT_B8G8R8A8_UNORM;
}
// From one camera's picture to another's, each where it stands.
void between_cameras(const float *from, const float *from_lens, const double *from_place, const float *to, const float *to_lens, const double *to_place, float out[16], float back[16])
{
	float moved[16], both[32];
	memcpy(moved, from, 64);
	for (int k = 0; k < 3; k++)
	{
		double sum = 0;
		for (int j = 0; j < 3 && from_place != nullptr; j++)
			sum += (from_place[j] - to_place[j]) * from[4 * j + k];
		moved[12 + k] = static_cast<float>(from[12 + k] - sum);
	}
	Latewarp::buildMatrixBuffer(both, moved, from_lens, to, to_lens);
	memcpy(out, both, 64);
	if (back != nullptr)
		memcpy(back, both + 16, 64);
}
} // namespace

bool RealWarp::init(ID3D12Device *device, std::string &why)
{
	if (tried_)
		return ready_;
	tried_ = true;
	device_ = device;
	const char *const entries[PASSES] = {"begin", "solid", "glass", "hold", "wipe", "land", "shrink", "remember", "label", "join", "clear_parts", "number_parts", "compare", "decide", "tell", "keep", "coverage", "reach", "main", "thorough", "mend"};
	D3D12_DESCRIPTOR_RANGE ranges[2] = {};
	ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
	ranges[0].NumDescriptors = SRVS;
	ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
	ranges[1].NumDescriptors = UAVS;
	ranges[1].OffsetInDescriptorsFromTableStart = SRVS;
	D3D12_ROOT_PARAMETER parameters[3] = {};
	parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
	parameters[0].DescriptorTable.NumDescriptorRanges = 2;
	parameters[0].DescriptorTable.pDescriptorRanges = ranges;
	for (int i = 1; i < 3; i++)
	{
		parameters[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
		parameters[i].Descriptor.ShaderRegister = i - 1;
	}
	D3D12_STATIC_SAMPLER_DESC sampler = {};
	sampler.Filter = D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
	sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
	sampler.MaxLOD = D3D12_FLOAT32_MAX;
	D3D12_ROOT_SIGNATURE_DESC desc = {};
	desc.NumParameters = 3;
	desc.pParameters = parameters;
	desc.NumStaticSamplers = 1;
	desc.pStaticSamplers = &sampler;
	ComPtr<ID3DBlob> blob, errors;
	if (FAILED(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors)) ||
		FAILED(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&signature_))))
	{
		why = "no root signature";
		return false;
	}
	D3D12_INDIRECT_ARGUMENT_DESC argument = {};
	argument.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH;
	D3D12_COMMAND_SIGNATURE_DESC indirect = {};
	indirect.ByteStride = sizeof(D3D12_DISPATCH_ARGUMENTS);
	indirect.NumArgumentDescs = 1;
	indirect.pArgumentDescs = &argument;
	if (FAILED(device->CreateCommandSignature(&indirect, nullptr, IID_PPV_ARGS(&indirect_))))
	{
		why = "no command signature";
		return false;
	}
	for (int i = 0; i < PASSES; i++)
	{
		ComPtr<ID3DBlob> code;
		errors.Reset();
		if (FAILED(D3DCompile(REAL_SOURCE, sizeof(REAL_SOURCE) - 1, "realwarp", nullptr, nullptr, entries[i], "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors)))
		{
			why = std::string(entries[i]) + " did not compile: " + (errors != nullptr ? std::string(static_cast<const char *>(errors->GetBufferPointer()), (std::min)(errors->GetBufferSize(), size_t(700))) : "?");
			return false;
		}
		D3D12_COMPUTE_PIPELINE_STATE_DESC state = {};
		state.pRootSignature = signature_.Get();
		state.CS = {code->GetBufferPointer(), code->GetBufferSize()};
		if (FAILED(device->CreateComputePipelineState(&state, IID_PPV_ARGS(&pipelines_[i]))))
		{
			why = std::string("no pipeline for ") + entries[i];
			return false;
		}
	}
	D3D12_DESCRIPTOR_HEAP_DESC views = {};
	views.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
	views.NumDescriptors = VIEWS * SETS;
	views.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
	D3D12_HEAP_PROPERTIES upload = {};
	upload.Type = D3D12_HEAP_TYPE_UPLOAD;
	D3D12_RESOURCE_DESC room = {};
	room.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
	room.Width = static_cast<uint64_t>(HOW) * SETS;
	room.Height = room.DepthOrArraySize = room.MipLevels = 1;
	room.SampleDesc.Count = 1;
	room.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
	static_assert(sizeof(How) <= HOW);
	if (FAILED(device->CreateDescriptorHeap(&views, IID_PPV_ARGS(&heap_))) ||
		FAILED(device->CreateCommittedResource(&upload, D3D12_HEAP_FLAG_NONE, &room, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&numbers_))) ||
		FAILED(numbers_->Map(0, nullptr, reinterpret_cast<void **>(&map_))))
	{
		why = "no room for its views";
		return false;
	}
	step_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
	ready_ = true;
	return true;
}

bool RealWarp::texture(Texture &to, uint32_t width, uint32_t height, DXGI_FORMAT format, bool written)
{
	if (to.it != nullptr)
		old_.push_back(to.it);
	to.it.Reset();
	D3D12_HEAP_PROPERTIES heap = {};
	heap.Type = D3D12_HEAP_TYPE_DEFAULT;
	D3D12_RESOURCE_DESC desc = {};
	desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
	desc.Width = width;
	desc.Height = height;
	desc.DepthOrArraySize = desc.MipLevels = 1;
	desc.Format = format;
	desc.SampleDesc.Count = 1;
	desc.Flags = written ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
	to.state = D3D12_RESOURCE_STATE_COMMON;
	return SUCCEEDED(device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, to.state, nullptr, IID_PPV_ARGS(&to.it)));
}

bool RealWarp::buffer(Texture &to, uint64_t bytes)
{
	if (to.it != nullptr)
		old_.push_back(to.it);
	to.it.Reset();
	D3D12_HEAP_PROPERTIES heap = {};
	heap.Type = D3D12_HEAP_TYPE_DEFAULT;
	D3D12_RESOURCE_DESC desc = {};
	desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
	desc.Width = bytes;
	desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
	desc.SampleDesc.Count = 1;
	desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
	desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
	to.state = D3D12_RESOURCE_STATE_COMMON;
	return SUCCEEDED(device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, to.state, nullptr, IID_PPV_ARGS(&to.it)));
}

bool RealWarp::objects(const Frame &f)
{
	const DXGI_FORMAT colour = f.scene->GetDesc().Format, depth = f.depth->GetDesc().Format;
	const uint32_t like[8] = {f.width, f.height, f.depthWidth, f.depthHeight, static_cast<uint32_t>(colour), static_cast<uint32_t>(depth)};
	if (memcmp(like, like_, sizeof(like)) == 0)
		return parts_.it != nullptr;
	memcpy(like_, like, sizeof(like));
	forget();
	parts_.it.Reset();
	const uint32_t w4 = f.width / 4, h4 = f.height / 4, w8 = f.width / 8, h8 = f.height / 8;
	bool all = true;
	for (uint32_t i = 0; i < RING; i++)
		all = all && texture(scene_[i], f.width, f.height, colour, false) && texture(depth_[i], f.depthWidth, f.depthHeight, depth, false) &&
			texture(held_[i], f.depthWidth, f.depthHeight, DXGI_FORMAT_R8_UNORM, true);
	for (int i = 0; i < 2; i++)
		all = all && texture(carried_[i], f.depthWidth, f.depthHeight, DXGI_FORMAT_R16G16B16A16_FLOAT, true) &&
			texture(score_[i], f.depthWidth, f.depthHeight, DXGI_FORMAT_R16_FLOAT, true) && texture(cover_[i], w4, h4, DXGI_FORMAT_R16_FLOAT, true) &&
			texture(known_[i], w4, h4, DXGI_FORMAT_R16G16_FLOAT, true) && texture(goes_[i], w8, h8, DXGI_FORMAT_R8_UNORM, true);
	// (Where things come to lie: no finer than its numbers go.)
	const uint32_t lw = (std::min)(f.depthWidth, 1920u), lh = (std::min)(f.depthHeight, 1080u);
	all = all && texture(solid_, f.depthWidth, f.depthHeight, DXGI_FORMAT_R8_UNORM, true) && texture(lands_, lw, lh, DXGI_FORMAT_R32_UINT, true) && texture(held_lands_, lw, lh, DXGI_FORMAT_R32_UINT, true) &&
		texture(look_, f.width, f.height, DXGI_FORMAT_R8G8B8A8_UNORM, true) && texture(prior_, w8 / 4 + 1, h8 / 4 + 1, DXGI_FORMAT_R32_FLOAT, true) &&
		buffer(rest_, 4ull * f.width * f.height) && buffer(rest_count_, 16) && buffer(gaps_, static_cast<uint64_t>(GAP) * (f.width * f.height / 3)) && buffer(gaps_count_, 16) && buffer(facts_, 64 * sizeof(int) + 4ull * ((lw + 15) / 16) * ((lh + 15) / 16)) && buffer(labels_, 8ull * w8 * h8) && buffer(parts_, 4ull * (PARTS * EACH + 1));
	if (!all)
		parts_.it.Reset();
	return all;
}

void RealWarp::turn(ID3D12GraphicsCommandList *list, Texture &one, D3D12_RESOURCE_STATES to)
{
	if (one.state == to)
		return;
	D3D12_RESOURCE_BARRIER b = {};
	b.Transition = {one.get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, one.state, to};
	list->ResourceBarrier(1, &b);
	one.state = to;
}

void RealWarp::run(ID3D12GraphicsCommandList *list, Pass pass, const std::vector<Bind> &reads, const std::vector<Bind> &writes, const How &how,
	D3D12_GPU_VIRTUAL_ADDRESS cameras, uint32_t across, uint32_t down, uint32_t times, ID3D12Resource *indirect)
{
	const uint32_t set = next_++ % SETS;
	ID3D12Resource *srv[SRVS] = {}, *uav[UAVS] = {};
	for (const Bind &one : reads)
	{
		srv[one.slot] = one.it;
		if (one.own != nullptr)
			turn(list, *one.own, READ);
	}
	for (const Bind &one : writes)
	{
		uav[one.slot] = one.it;
		if (one.own != nullptr)
			turn(list, *one.own, WRITE);
	}
	D3D12_CPU_DESCRIPTOR_HANDLE at = heap_->GetCPUDescriptorHandleForHeapStart();
	at.ptr += static_cast<size_t>(set) * VIEWS * step_;
	for (uint32_t i = 0; i < SRVS; i++, at.ptr += step_)
	{
		D3D12_SHADER_RESOURCE_VIEW_DESC v = {};
		v.Format = srv[i] != nullptr ? seen_as(srv[i]->GetDesc().Format) : i == 15 || i == 30 ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R8G8B8A8_UNORM;
		v.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
		v.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		v.Texture2D.MipLevels = 1;
		if (i >= 31)
		{
			v.Format = DXGI_FORMAT_UNKNOWN;
			v.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
			v.Buffer = {0, 4, 4, D3D12_BUFFER_SRV_FLAG_NONE};
			if (i == 32)
				v.Buffer = {0, srv[i] != nullptr ? static_cast<UINT>(srv[i]->GetDesc().Width / GAP) : 1, GAP, D3D12_BUFFER_SRV_FLAG_NONE};
		}
		device_->CreateShaderResourceView(srv[i], &v, at);
	}
	for (uint32_t i = 0; i < UAVS; i++, at.ptr += step_)
	{
		D3D12_UNORDERED_ACCESS_VIEW_DESC v = {};
		if ((i >= 10 && i < 13) || i >= 15)
		{
			v.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
			v.Buffer.StructureByteStride = i == 17 ? GAP : 4;
			v.Buffer.NumElements = uav[i] != nullptr ? static_cast<UINT>(uav[i]->GetDesc().Width / v.Buffer.StructureByteStride) : 1;
		}
		else
		{
			v.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
			v.Format = uav[i] != nullptr ? seen_as(uav[i]->GetDesc().Format) : i == 4 || i == 14 ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R32_FLOAT;
		}
		device_->CreateUnorderedAccessView(uav[i], nullptr, &v, at);
	}
	memcpy(map_ + static_cast<size_t>(HOW) * set, &how, sizeof(how));
	D3D12_GPU_DESCRIPTOR_HANDLE table = heap_->GetGPUDescriptorHandleForHeapStart();
	table.ptr += static_cast<uint64_t>(set) * VIEWS * step_;
	const D3D12_GPU_VIRTUAL_ADDRESS numbers = numbers_->GetGPUVirtualAddress() + static_cast<uint64_t>(HOW) * set;
	list->SetComputeRootDescriptorTable(0, table);
	list->SetComputeRootConstantBufferView(1, cameras != 0 ? cameras : numbers);
	list->SetComputeRootConstantBufferView(2, numbers);
	list->SetPipelineState(pipelines_[pass].Get());
	D3D12_RESOURCE_BARRIER done = {};
	done.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
	for (uint32_t i = 0; i < times; i++)
	{
		if (indirect != nullptr)
			list->ExecuteIndirect(indirect_.Get(), 1, indirect, 0, nullptr, 0);
		else
			list->Dispatch(across, down, 1);
		list->ResourceBarrier(1, &done);
	}
	if (clock != nullptr)
	{
		ticked.push_back(pass);
		list->EndQuery(clock, D3D12_QUERY_TYPE_TIMESTAMP, ticks++);
	}
}

bool RealWarp::prepare(ID3D12GraphicsCommandList *list, const Frame &f)
{
	if (!ready_ || f.scene == nullptr || f.depth == nullptr || f.worldToView == nullptr || f.viewToClip == nullptr || !objects(f))
		return false;
	const uint32_t before = at_;
	Camera now = {};
	const Camera &last = camera_[before];
	memcpy(now.view, f.worldToView, 64);
	memcpy(now.clip, f.viewToClip, 64);
	memcpy(now.hud, f.hudWorldToView != nullptr ? f.hudWorldToView : f.worldToView, 64);
	for (int k = 0; k < 3; k++)
		now.place[k] = f.place != nullptr ? f.place[k] : 0;
	now.number = ++number_;
	now.has_arm = !f.firstPerson && f.arm != nullptr;
	for (int j = 0; j < 3 && now.has_arm; j++)
		now.arm[j] = f.arm[0] * now.view[4 * j] + f.arm[2] * now.view[4 * j + 1] + f.arm[1] * now.view[4 * j + 2];
	double far_off = 0;
	for (int k = 0; k < 3; k++)
		far_off += (now.place[k] - last.place[k]) * (now.place[k] - last.place[k]);
	// (Put somewhere else, another lens, or another way of looking: nothing before it is of use.)
	if (f.cut || far_off > 5.0 * 5.0 || std::fabs(now.clip[5] - last.clip[5]) > 0.12f * std::fabs(now.clip[5]) || f.firstPerson != first_person_)
		forget();
	if (any_)
	{
		// The one that was the newest takes the first place; the one that had it stays if it is far enough from the next.
		const auto apart = [&](const Camera &a, const Camera &b) {
			double along = 0, step = 0;
			for (int k = 0; k < 3; k++)
			{
				along += static_cast<double>(a.view[4 * k + 2]) * b.view[4 * k + 2];
				step += (a.place[k] - b.place[k]) * (a.place[k] - b.place[k]);
			}
			return std::acos(std::clamp(along, -1.0, 1.0)) * std::fabs(a.clip[0]) * 0.5 > 0.06 || step > 0.4 * 0.4; // (a share of the picture's width)
		};
		if (kept_ == 0)
			kept_ = 1;
		else if (kept_ == 1 || apart(camera_[before_[0]], camera_[before_[1]]))
		{
			kept_ = (std::min)(kept_ + 1, KEYS + 1);
			for (uint32_t i = kept_ - 1; i > 0; i--)
				before_[i] = before_[i - 1];
		}
		before_[0] = before;
		// (A place none of them has.)
		for (at_ = 0; at_ == before || std::find(before_, before_ + kept_, at_) != before_ + kept_; at_++)
			;
	}
	any_ = true;
	camera_[at_] = now;
	first_person_ = f.firstPerson;
	has_motion_ = f.motion != nullptr;
	has_hud_ = f.layer != nullptr;
	How &how = how_;
	memset(&how, 0, sizeof(how));
	for (uint32_t i = 0; i < kept_; i++)
	{
		const Camera &then = camera_[before_[i]];
		between_cameras(now.view, now.clip, now.place, then.view, then.clip, then.place, how.back[i], how.forth[i]);
	}
	for (uint32_t i = 1; i < kept_; i++)
		how.ages[i - 1] = static_cast<float>(now.number - camera_[before_[i]].number);
	how.lens[0] = now.clip[0];
	how.lens[1] = now.clip[5];
	how.lens[2] = now.clip[8];
	how.lens[3] = now.clip[9];
	const bool car = now.has_arm && kept_ > 0 && last.has_arm;
	if (car)
	{
		// (As though the world went along with the car: each camera stands where it does from it.)
		between_cameras(now.view, now.clip, now.arm, last.view, last.clip, last.arm, how.with_car, nullptr);
		how.anchor[0] = static_cast<float>(-f.arm[0]);
		how.anchor[1] = static_cast<float>(-f.arm[2]);
		how.anchor[2] = static_cast<float>(-f.arm[1]);
		how.anchor[3] = 4.5f;
	}
	between_cameras(now.view, now.clip, nullptr, now.hud, now.clip, nullptr, how.to_hud, nullptr);
	if (hud_kept_)
		between_cameras(now.hud, now.clip, nullptr, last.hud, last.clip, nullptr, how.hud_before, nullptr);
	else
		for (int k = 0; k < 4; k++)
			how.hud_before[5 * k] = 1;
	how.size[0] = static_cast<float>(f.width);
	how.size[1] = static_cast<float>(f.height);
	how.dsize[0] = static_cast<float>(f.depthWidth);
	how.dsize[1] = static_cast<float>(f.depthHeight);
	how.motion_scale[0] = f.motionScale[0];
	how.motion_scale[1] = f.motionScale[1];
	how.clip_z = now.clip[10];
	how.near_z = now.clip[14];
	how.frames = kept_;
	camera_[at_].behind = kept_;
	// Fade the extra coverage as the baseline increases. The ray at infinity
	// is less reliable with parallax. Keep the chase camera on its own path.
	if (kept_ && f.firstPerson)
		how.edge_history = std::clamp((1.8f - static_cast<float>(std::sqrt(far_off))) / 0.4f, 0.0f, 1.0f);
	how.flags = (has_motion_ ? 1u : 0u) | (first_person_ ? 2u : 0u) | (has_hud_ ? 8u : 0u) | (hud_kept_ ? 16u : 0u) | (car ? 64u : 0u) | (f.scene != nullptr && eight_bits(f.scene->GetDesc().Format) ? 128u : 0u);

	ID3D12DescriptorHeap *heaps[] = {heap_.Get()};
	list->SetDescriptorHeaps(1, heaps);
	list->SetComputeRootSignature(signature_.Get());
	// A copy of the frame for those to come.
	{
		turn(list, scene_[at_], D3D12_RESOURCE_STATE_COPY_DEST);
		turn(list, depth_[at_], D3D12_RESOURCE_STATE_COPY_DEST);
		D3D12_RESOURCE_BARRIER b[2] = {};
		b[0].Transition = {f.scene, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, READ, D3D12_RESOURCE_STATE_COPY_SOURCE};
		b[1].Transition = {f.depth, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, READ, D3D12_RESOURCE_STATE_COPY_SOURCE};
		list->ResourceBarrier(2, b);
		const auto copy = [&](ID3D12Resource *from, ID3D12Resource *to, uint32_t width, uint32_t height) {
			D3D12_TEXTURE_COPY_LOCATION s = {}, t = {};
			s.pResource = from;
			t.pResource = to;
			const D3D12_BOX box = {0, 0, 0, width, height, 1};
			list->CopyTextureRegion(&t, 0, 0, 0, &s, &box);
		};
		copy(f.scene, scene_[at_].get(), f.width, f.height);
		copy(f.depth, depth_[at_].get(), f.depthWidth, f.depthHeight);
		for (D3D12_RESOURCE_BARRIER &one : b)
			std::swap(one.Transition.StateBefore, one.Transition.StateAfter);
		list->ResourceBarrier(2, b);
	}
	const auto groups = [](uint32_t n) { return (n + 7) / 8; };
	const uint32_t dx = groups(f.depthWidth), dy = groups(f.depthHeight), w4 = f.width / 4, h4 = f.height / 4, w8 = f.width / 8, h8 = f.height / 8;
	const uint32_t one_before = kept_ > 0 ? before_[0] : (at_ + 1) % RING, was = turn_;
	turn_ ^= 1;
	Texture &score = score_[turn_], &score_was = score_[was];
	const Bind scene = own(0, scene_[at_]), depth = own(2, depth_[at_]), motion = given(3, f.motion), facts = own(10, facts_);
	run(list, BEGIN, {}, {facts}, how, 0, 1, 1);
	run(list, SOLID, {depth, motion, own(7, depth_[one_before]), own(8, held_[one_before])}, {own(1, solid_), facts}, how, 0, dx, dy);
	std::vector<Bind> clear = {scene, depth, motion, own(21, solid_), own(5, score_was)};
	for (uint32_t i = 0; i < kept_; i++)
	{
		const uint32_t it = before_[i], slot = i < 3 ? 6 + 3 * i : 23 + 3 * (i - 3);
		clear.push_back(own(slot, scene_[it]));
		clear.push_back(own(slot + 1, depth_[it]));
		clear.push_back(own(slot + 2, held_[it]));
	}
	run(list, GLASS, clear, {own(2, score), facts}, how, 0, dx, dy);
	run(list, HOLD, {scene, depth, motion, own(21, solid_), own(5, score), own(29, carried_[was]), own(8, held_[one_before])}, {own(3, held_[at_]), own(13, carried_[turn_]), facts}, how, 0, dx, dy);
	if (has_hud_)
	{
		const Bind cover = own(16, cover_[turn_]), cover_was = own(17, cover_[was]), known = own(18, known_[turn_]), labels = own(11, labels_), parts = own(12, parts_);
		const uint32_t cx = groups(w4), cy = groups(h4), ex = groups(w8), ey = groups(h8);
		run(list, SHRINK, {given(1, f.layer)}, {own(5, cover_[turn_])}, how, 0, cx, cy);
		run(list, REMEMBER, {cover, cover_was, own(18, known_[was])}, {own(6, known_[turn_])}, how, 0, cx, cy);
		run(list, LABEL, {cover, known}, {labels}, how, 0, ex, ey);
		run(list, JOIN, {cover, known}, {labels}, how, 0, ex, ey, 10);
		run(list, CLEAR_PARTS, {}, {parts}, how, 0, (PARTS * EACH + 64) / 64, 1);
		run(list, NUMBER_PARTS, {}, {labels, parts}, how, 0, ex, ey);
		run(list, COMPARE, {cover, cover_was, own(22, goes_[was])}, {labels, parts}, how, 0, ex, ey);
		run(list, DECIDE, {}, {own(9, prior_), parts}, how, 0, PARTS / 64, 1);
		run(list, TELL, {cover}, {own(7, goes_[turn_]), own(9, prior_), labels, parts}, how, 0, ex, ey);
		run(list, KEEP, {scene, given(1, f.layer), cover, known, own(19, goes_[turn_])}, {own(8, look_)}, how, 0, groups(f.width), groups(f.height));
	}
	hud_kept_ = has_hud_;
	// (Readable from here on, by whoever draws a picture of this frame.)
	for (Texture *one : {&held_[at_], &carried_[turn_], &goes_[turn_], &known_[turn_], &look_, &facts_})
		turn(list, *one, READ);
	for (uint32_t i = 0; i <= kept_; i++)
		for (Texture *one : {&scene_[i == 0 ? at_ : before_[i - 1]], &depth_[i == 0 ? at_ : before_[i - 1]], &held_[i == 0 ? at_ : before_[i - 1]]})
			turn(list, *one, READ);
	return true;
}

bool RealWarp::make(ID3D12GraphicsCommandList *list, const Picture &p)
{
	if (!ready_ || parts_.it == nullptr || p.output == nullptr || p.cameras == 0 || how_.size[0] == 0)
		return false;
	How how = how_;
	how.ahead = p.ahead;
	const bool hud = has_hud_ && p.layer != nullptr, motion = has_motion_ && p.motion != nullptr;
	how.flags = (how.flags & ~(1u | 8u)) | (motion ? 1u : 0u) | (hud ? 8u : 0u) | (p.moved || (p.ahead != 0 && motion) ? 4u : 0u) | (p.drawOut ? 32u : 0u);
	ID3D12DescriptorHeap *heaps[] = {heap_.Get()};
	list->SetDescriptorHeaps(1, heaps);
	list->SetComputeRootSignature(signature_.Get());
	const auto groups = [](uint32_t n) { return (n + 7) / 8; };
	const Bind depth = own(2, depth_[at_]), mv = given(3, motion ? p.motion : nullptr), held = own(4, held_[at_]);
	run(list, COVERAGE, {}, {own(10, facts_), own(16, rest_count_), own(18, gaps_count_)}, how, p.cameras, 1, 1);
	run(list, REACH, {}, {own(10, facts_)}, how, p.cameras, 1, 1);
	if (how.flags & 4u)
	{
		const D3D12_RESOURCE_DESC like = lands_.get()->GetDesc();
		const uint32_t lx = groups(static_cast<uint32_t>(like.Width)), ly = groups(like.Height);
		run(list, WIPE, {}, {own(4, lands_), own(14, held_lands_), own(10, facts_)}, how, p.cameras, lx, ly);
		run(list, LAND, {depth, mv, held, own(29, carried_[turn_]), own(7, depth_[before_[0]]), own(8, held_[before_[0]])}, {own(4, lands_), own(14, held_lands_), own(10, facts_)}, how, p.cameras, lx, ly);
	}
	std::vector<Bind> reads = {own(0, scene_[at_]), given(1, hud ? p.layer : nullptr), depth, mv, held, own(15, lands_), own(30, held_lands_), own(18, known_[turn_]), own(19, goes_[turn_]), own(20, look_), own(29, carried_[turn_])};
	for (uint32_t i = 0; i < how.frames; i++)
	{
		const uint32_t it = before_[i], slot = i < 3 ? 6 + 3 * i : 23 + 3 * (i - 3);
		reads.push_back(own(slot, scene_[it]));
		reads.push_back(own(slot + 1, depth_[it]));
		reads.push_back(own(slot + 2, held_[it]));
	}
	run(list, MAIN, reads, {given(0, p.output), own(10, facts_), own(15, rest_), own(16, rest_count_)}, how, p.cameras, groups(static_cast<uint32_t>(how.size[0])), groups(static_cast<uint32_t>(how.size[1])));
	// (How many there are is read by the shader too: both at once, in a state for reading.)
	constexpr D3D12_RESOURCE_STATES COUNTED = static_cast<D3D12_RESOURCE_STATES>(READ | D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
	reads.push_back(given(31, rest_count_.get()));
	turn(list, rest_count_, COUNTED);
	run(list, THOROUGH, reads, {given(0, p.output), own(10, facts_), own(15, rest_), own(17, gaps_), own(18, gaps_count_)}, how, p.cameras, 0, 0, 1, rest_count_.get());
	reads.back() = given(31, gaps_count_.get());
	turn(list, gaps_count_, COUNTED);
	reads.push_back(own(32, gaps_));
	run(list, MEND, reads, {given(0, p.output), own(10, facts_)}, how, p.cameras, 0, 0, 1, gaps_count_.get());
	return true;
}
