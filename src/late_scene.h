#pragma once
#include <d3d12.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include "latewarp.h"
#include <algorithm>
#include <string>
#include <vector>

// The last turn of a finished picture (frame generation's or the game's own) to where the mouse is by now.
//
// - The world turns by the whole of it, everywhere alike. A turn that is cut short or let off near things shows the camera's
//   guess, which is another in every frame: the picture jumps.
// - What the camera holds (the gun, the hands; from outside, the car) does not depend on the turn and is left as it is. It is
//   told by its motion (see realwarp.hlsl.h), not by how near it is: a car's inside turns with the world.
// - Where the world comes out from behind what is held, or from beyond the picture's edge, it is taken from another of the
//   game's frames that shows it, each place found there by its depth. (The picture itself was stretched over the strip once:
//   at 50 frames a second in a quick turn, railings and signs bent like rubber beside the gun.) Those are
//   brought to this picture's light and tint first: an older frame's as it was stood beside the gun as a dark or pale ghost of
//   it. Where none has the place it gets the colours of the strip's far side, soft.
// - Glass on what is held (a sight) goes with the world or stays with the thing as a whole, by which of the two it is seen to do.
// - From outside the camera swings around the car, and every place goes by its own distance. Each place of the depth is carried to
//   where it is seen from the new camera (PLACE_*), and the picture is taken from there: straight lines stay straight, the car
//   turns as the thing it is. (It went by the depth smoothed over windows once: by far ones the road floated and the view
//   jumped, by near ones roads and walls bent around the car.)
// - Frame generation puts a place halfway along its motion, in a straight line, and not where a camera halfway would see it: in
//   a quick turn the two are tens of pixels apart. So there a place is looked up by its motion (PLACE_*), or every other
//   picture would be off.
// - The HUD is laid on last. What of it marks a place in the world goes with the world.
class LateScene
{
	template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
public:
	static constexpr UINT OTHERS = 5; // the game's other frames a picture may take from
private:
	enum Pass { CLEAR, SPREAD, GROW, ACROSS, DOWN, GRID, GATHER, PULL, PUSH, OPEN, WARP, WIPE, PLACE_DRAWN, PLACE_NEAREST, PLACE, WARP_OUTSIDE, PASSES };
	static constexpr UINT LEVELS = 3, CELL = 32; // (each size a quarter as wide as the one before)
	static constexpr UINT SRVS = 16 + 3 * OTHERS, UAVS = 2, VIEWS = SRVS + UAVS, SLOTS = 8;
	static constexpr UINT NUMBERS = 32, MAP = 1024; // (root constants; bytes of `numbers` for a slot)
	static constexpr D3D12_RESOURCE_STATES READ = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, WRITE = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
	struct Own { Ptr<ID3D12Resource> it; D3D12_RESOURCE_STATES state = READ; };
	Ptr<ID3D12Device> owner;
	Ptr<ID3D12RootSignature> root;
	Ptr<ID3D12PipelineState> pipelines[PASSES];
	Ptr<ID3D12DescriptorHeap> heap;
	Own spread, mask, tiles, across, reach, field;
	Own nearest, places; // (from outside: what is nearest at each place, as it will be seen and as it was drawn; where the picture has it)
	Ptr<ID3D12Resource> cells; // (the world to be seen, and how the other frames differ from it, coarse to coarser)
	UINT cells_for[2] = {};
	Ptr<ID3D12Resource> numbers; // (for each slot: from the picture's camera to each of the others')
	uint8_t *map = nullptr;
	UINT stride = 0, made_for[2] = {}, places_for[2] = {};
	std::vector<Ptr<ID3D12Resource>> old; // (of another size: the card may still be at them)
	static constexpr char source[] = R"(
Texture2D<float4> src : register(t0);      // the picture without its HUD
Texture2D<float4> ui : register(t1);       // the game's frame with its HUD, and the HUD's cover
Texture2D<float4> base : register(t2);     // the game's frame without
Texture2D<float> zbuf : register(t3);
Texture2D<float> held : register(t4);      // of the game's frame: what the camera holds
Texture2D<float4> carried : register(t5);  // where that was in the frame before
Texture2D<float> mask : register(t6);      // the same for this picture, a little wider
Texture2D<float> reach : register(t7);     // how many tiles off the nearest one with any of it is
Texture2D<float2> field : register(t8);
Texture2D<float> goes : register(t9);      // the HUD in cells of 8: 1 goes with the world
Texture2D<float2> known : register(t10);
Texture2D<float4> look : register(t11);    // what of the HUD stays, where something that goes is over it
Texture2D<float4> scenes[5] : register(t12); // others of the game's frames without their HUD, the likeliest first
Texture2D<float> depths[5] : register(t17);
Texture2D<float> helds[5] : register(t22);
StructuredBuffer<int> facts : register(t27);
SamplerState linearClamp : register(s0);
Texture2D<float4> motion : register(t28);  // of the game's frame, to the one before
Texture2D<float4> places : register(t29);  // from outside: see PLACE
Texture2D<uint> drawn_near : register(t30); // (its lower half: how near what the game's frame shows is in this picture as drawn; 0: nothing of it)
// (fromNewest: from the game's frame to this picture's camera; toBefore: to the frame before it. The second of each for what the camera follows.)
cbuffer Others : register(b2) { row_major float4x4 toOther[5]; row_major float4x4 fromNewest[2]; row_major float4x4 toBefore[2]; };
cbuffer Pose : register(b0) { row_major float4x4 toDrawn; row_major float4x4 toAimed; };
cbuffer Params : register(b1) { row_major float4x4 toHud; float2 size; float2 ds; float z0; float nearZ; float orbit; float sdr; float part; float hud; float others; float level; float2 motionScale; float fresh; float unused; };
// A picture of one in CELL the size, and smaller ones of that: what of the world is to be seen at each place, and by how much each of the
// other frames differs from it there. (Thirteen to a cell: the picture and the five differences; from the second size on the same six
// again for what is seen through an opening of what is held; and which of the two the cell is.)
#if PASS > 2
RWStructuredBuffer<float4> cellsOf : register(u2);
#else
RWByteAddressBuffer tally : register(u2); // (after the last cell: how much of the glass goes with the world, and how much with the thing held)
#endif
static const uint EACH = 13, KIND = 12;
uint2 across_at(uint l) { uint2 n = uint2(size + CELL - 1) / CELL; for (uint i = 0; i < l; i++) n = (n + 3) / 4; return n; }
uint start_of(uint l) { uint a = 0; for (uint i = 0; i < l; i++) { const uint2 n = across_at(i); a += n.x * n.y; } return a; }
static const float TILE = 8, FAR = 24;
static const float2 cells = float2(64,36);
#if PASS == 0
RWTexture2D<float> dst : register(u0);
[numthreads(8,8,1)]
void main(uint3 id : SV_DispatchThreadID)
{
	dst[id.xy] = 0;
	// (What the pictures before told counts on, by three quarters each: it must not go to and fro.)
	if (all(id.xy == 0))
	{
		const uint at = start_of(SIZES) * EACH * 16;
		uint2 told = tally.Load2(at);
		if (any(told > 100000000)) told = 0;
		tally.Store2(at, told * 3 / 4);
	}
}
#elif PASS == 1
// A picture between two frames has what is held between where it was and where it is.
RWTexture2D<float> dst : register(u0);
[numthreads(8,8,1)]
void main(uint3 id : SV_DispatchThreadID)
{
	if (any(id.xy >= uint2(ds)) || held[id.xy] <= 0.0) return;
	const float2 by = carried[id.xy].xy * ds * part;
	float is = 1;
	// Glass (0.8). What is seen through it goes with the world, what is on it with the thing held: told by which of the two the
	// last frame agrees with, around here; and all of the glass goes one way: piece by piece it would be in shards.
	[branch] if (orbit <= 0 && others > 0 && held[id.xy] < 0.9)
	{
		const float2 uv = (id.xy + 0.5) / ds, here = uv + by / ds;
		const float2 stuck = part > 0 ? uv : uv + carried[id.xy].xy;
		const float4 q = mul(float4(here * float2(2,-2) + float2(-1,1), zbuf[id.xy], 1), toOther[0]);
		const float2 gone = q.xy / max(q.w, 0.2) * float2(0.5,-0.5) + 0.5;
		float3 a[12], b[12], c[12], ma = 0, mb = 0, mc = 0;
		[unroll] for (int i = 0; i < 12; i++)
		{
			const float2 off = 15 * sqrt((i + 0.5) / 12) * float2(cos(i * 2.39996), sin(i * 2.39996)) / ds;
			a[i] = src.SampleLevel(linearClamp, here + off, 0).rgb; b[i] = scenes[0].SampleLevel(linearClamp, stuck + off, 0).rgb; c[i] = scenes[0].SampleLevel(linearClamp, gone + off, 0).rgb;
			ma += a[i] / 12; mb += b[i] / 12; mc += c[i] / 12;
		}
		float on_it = 0, behind = 0;
		[unroll] for (int j = 0; j < 12; j++)
		{
			on_it += min(dot(abs(a[j] - ma - b[j] + mb), 1), 0.5);
			behind += min(dot(abs(a[j] - ma - c[j] + mc), 1), 0.5);
		}
		is = 0.7;
		if (on_it > behind * 1.35 + 0.12) tally.InterlockedAdd(start_of(SIZES) * EACH * 16, 16);
		else if (behind > on_it * 1.35 + 0.12) tally.InterlockedAdd(start_of(SIZES) * EACH * 16 + 4, 16);
	}
	// A stationary mask must land identically on both pictures. The
	// previous unconditional 2x2 write pushed it down and right even at rest.
	const int2 to = int2(id.xy) + int2(floor(by));
	const float2 f = frac(by);
	// Splat to nearby texels only where their bilinear weight is significant.
	[unroll] for (int k = 0; k < 4; k++)
	{
		const int2 side = int2(k & 1, k >> 1);
		if (any(lerp(1-f, f, float2(side)) < 0.16)) continue;
		const int2 q = to + side;
		if (all(q >= 0) && all(q < int2(ds))) dst[q] = is;
	}
	// (What comes in over the picture's edge was there before it as far as it has come.)
	const int2 out_by = int2(id.x == 0 ? -1 : id.x + 1 == uint(ds.x) ? 1 : 0, id.y == 0 ? -1 : id.y + 1 == uint(ds.y) ? 1 : 0);
	if (any(out_by != 0))
		[loop] for (int n = 1; n <= 48; n++)
		{
			const int2 q = to + int2(round(f)) + out_by * n;
			if (any(q < 0) || any(q >= int2(ds))) break;
			dst[q] = is;
		}
}
#elif PASS == 2
RWTexture2D<float> dst : register(u0);
RWTexture2D<float> tile_to : register(u1);
groupshared uint any_of;
[numthreads(8,8,1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
	if (lane == 0) any_of = 0;
	GroupMemoryBarrierWithGroupSync();
	// (Where nothing tells, as at rest, glass stays with the thing.)
	const uint2 told = tally.Load2(start_of(SIZES) * EACH * 16);
	const bool sticks = orbit > 0 || told.x * 2 <= told.y;
	// (A share, and not yes or no: its outline would be a staircase of the mask's pixels, two of the picture's each.)
	static const float share[3] = {0.4, 0.24, 0.06};
	float sum = 0;
	[loop] for (int y = -2; y <= 2; y++)
		[loop] for (int x = -2; x <= 2; x++)
		{
			const float one = held[clamp(int2(id.xy) + int2(x,y), 0, int2(ds) - 1)];
			sum += share[abs(x)] * share[abs(y)] * (one > 0.9 || (sticks && one > 0.4) ? 1.0 : 0.0);
		}
	const float is = saturate(sum * 1.25);
	dst[id.xy] = is;
	if (is > 0) InterlockedOr(any_of, 1);
	GroupMemoryBarrierWithGroupSync();
	if (lane == 0) tile_to[group.xy] = any_of ? 1.0 : 0.0;
}
#elif PASS == 3 || PASS == 4
// How far off the nearest tile with any of it is, the longer of the two ways: along the rows, then along the columns.
RWTexture2D<float> dst : register(u0);
[numthreads(8,8,1)]
void main(uint3 id : SV_DispatchThreadID)
{
	uint w, h; dst.GetDimensions(w, h);
	float best = FAR;
	[loop] for (int k = -int(FAR); k <= int(FAR); k++)
	{
#if PASS == 3
		const int2 q = int2(id.x + k, id.y);
		if (q.x >= 0 && q.x < int(w) && reach[q] > 0) best = min(best, abs(k));
#else
		const int2 q = int2(id.x, id.y + k);
		if (q.y >= 0 && q.y < int(h)) best = min(best, max(abs(k), reach[q] * 255.0));
#endif
	}
	dst[id.xy] = best / 255.0;
}
#elif PASS == 5
// The depth (one over the distance) over wide windows that overlap, of what is not held.
// (From outside, beside it: that of the car itself, or of whoever is looked at. Where it is not, that of what the view turns around.)
RWTexture2D<float2> dst : register(u0);
groupshared float4 sums[64];
[numthreads(8,8,1)]
void main(uint3 id : SV_GroupID, uint3 tid : SV_GroupThreadID, uint lane : SV_GroupIndex)
{
	if (any(id.xy >= uint2(cells))) return;
	// (From outside it is the turn itself that goes by this depth. There the windows are narrow and tall, or uprights bow with
	// it, and the mean is of fourth roots, close to the farthest: with the road and what passes by counted in full, all that
	// is far off would go along with them, and the whole view jump with every change of the turn.)
	const bool outside = orbit > 0;
	// With a bounded arc, use a compact continuous field. Give the nearer
	// surface more weight at silhouettes so a roofline follows the car.
	const bool driving = outside && level > 0;
	const float2 wide = driving ? float2(0.55,0.55) : outside ? float2(0.5, 2.5) : 1;
	const float2 flat = driving ? float2(0.25,0.25) : outside ? float2(0.3, 1) : 0.6;
	float4 all_of = 0;
	[loop] for (int y = tid.y; y < 40; y += 8)
		[loop] for (int x = tid.x; x < 40; x += 8)
		{
			const float2 q = ((float2(x,y) + 0.5) * 0.1 - 2) * wide;
			const float2 uv = (id.xy + 0.5 + q) / cells;
			const int2 at = min(int2(saturate(uv) * ds), int2(ds) - 1);
			const float2 falloff = 1 - smoothstep(flat, 2.0 * wide, abs(q));
			const float w = falloff.x * falloff.y * (held[at] > 0.0 ? 0.001 : 1.0);
			const float z = min(zbuf[at] - z0, nearZ / 1.5);
			const float weight = driving ? w * (max(z,0) + orbit*0.08) : w;
			all_of.xy += float2((outside && !driving ? sqrt(sqrt(max(z, 0))) : z) * weight, weight);
			[branch] if (outside)
			{
				const float2 near_by = (float2(x,y) + 0.5) * 0.1 - 2, its = 1 - smoothstep(0.6, 2.0, abs(near_by));
				const int2 there = min(int2(saturate((id.xy + 0.5 + near_by) / cells) * ds), int2(ds) - 1);
				const float much = held[there] > 0.0 ? its.x * its.y : 0;
				all_of.zw += float2(min(zbuf[there] - z0, nearZ / 1.5) * much, much);
			}
		}
	sums[lane] = all_of;
	[unroll] for (uint span = 32; span > 0; span >>= 1)
	{
		GroupMemoryBarrierWithGroupSync();
		if (lane < span) sums[lane] += sums[lane + span];
	}
	float mean = sums[0].x / max(sums[0].y, 1e-6);
	if (outside && !driving) { mean *= mean; mean *= mean; }
	if (lane == 0) dst[id.xy] = float2(mean, (sums[0].z + orbit * 4) / (sums[0].w + 4));
}
#elif PASS == 7
// Sixteen cells into one of the next size. Of the differences those count that agree with each other: the light is the same all
// around, and what differs by itself is somebody who walked there.
// (A thread for each of the twelve, and its cells read all at once: one after the other most of the time is waiting.)
[numthreads(8,8,12)]
void main(uint3 id : SV_DispatchThreadID)
{
	const uint l = uint(level);
	const uint2 from = across_at(l), to = across_at(l + 1);
	if (any(id.xy >= to)) return;
	const uint b = (start_of(l + 1) + id.y * to.x + id.x) * EACH, a = start_of(l);
	const uint set = id.z / 6, t = id.z % 6;
	float4 v[16];
	[unroll] for (uint k = 0; k < 16; k++)
	{
		const uint2 q = min(id.xy * 4 + uint2(k & 3, k >> 2), from - 1);
		const uint at = (a + q.y * from.x + q.x) * EACH;
		v[k] = cellsOf[at + (l == 0 ? t : id.z)];
		if (l == 0 && (cellsOf[at + KIND].z > 1.5) != (set == 1)) v[k] = 0;
	}
	float4 sum = 0;
	[unroll] for (uint turn = 0; turn < 3; turn++)
	{
		if (t == 0 && turn > 0) break;
		const float3 about = sum.rgb / max(sum.w, 1e-5);
		const float strict = turn == 0 ? 0 : turn == 1 ? 100 : 800;
		float4 now = 0;
		[unroll] for (uint m = 0; m < 16; m++)
		{
			const float3 d = v[m].rgb / max(v[m].w, 1e-5) - about;
			now += v[m] / 16 / (1 + dot(d, d) * strict);
		}
		sum = now;
	}
	cellsOf[b + id.z] = sum;
}
#elif PASS == 8
// And back: where a cell has nothing, or little, or what nothing around there agrees with, what the coarser ones have.
[numthreads(8,8,12)]
void main(uint3 id : SV_DispatchThreadID)
{
	const uint l = uint(level);
	const uint2 n = across_at(l), up = across_at(l + 1);
	if (any(id.xy >= n)) return;
	const uint me = (start_of(l) + id.y * n.x + id.x) * EACH, a = start_of(l + 1);
	const float2 pos = (id.xy + 0.5) / 4 - 0.5, f = frac(pos);
	const int2 c = int2(floor(pos));
	const bool top = l + 2 >= SIZES; // (the coarsest has none over it: divided by its own weight)
	const uint first = l == 0 && cellsOf[me + KIND].z > 1.5 ? 6 : 0;
	const uint j = id.z;
	if (l == 0 && j >= 6) return;
	const uint t = j % 6;
	float4 over = 0;
	[unroll] for (uint k = 0; k < 4; k++)
	{
		const uint2 side = uint2(k & 1, k >> 1), q = uint2(clamp(c + int2(side), 0, int2(up) - 1));
		over += (side.x ? f.x : 1 - f.x) * (side.y ? f.y : 1 - f.y) * cellsOf[(a + q.y * up.x + q.x) * EACH + first + j];
	}
	over.rgb = over.w > 1e-5 ? over.rgb / over.w : 0;
	const float4 v = cellsOf[me + j];
	const float3 own = v.w > 1e-5 ? v.rgb / v.w : over.rgb, d = abs(own - over.rgb);
	float sure = over.w > 1e-5 ? smoothstep(0, 0.5, v.w) : 1;
	if (t > 0 && over.w > 1e-5) sure *= 1 - smoothstep(0.03, 0.09, max(d.r, max(d.g, d.b)));
	cellsOf[me + j] = float4(lerp(over.rgb, own, sure), max(v.w, over.w) > 1e-5 ? 1 : 0);
}
#elif PASS == 11
RWTexture2D<uint> dst : register(u0);
RWTexture2D<float4> also : register(u1);
[numthreads(8,8,1)]
void main(uint3 id : SV_DispatchThreadID) { dst[id.xy] = 0; also[id.xy] = 0; }
#elif PASS >= 12 && PASS <= 14
// Where each place of the game's depth is in this picture as it was drawn (uv, z), and where it is to be seen (uv and z).
// 12: how near the nearest is that the drawn picture has at each place; 13: the same as it is to be seen; 14: of that nearest, the
// way from where it is to be seen back to where the picture has it (xy, in the depth's pixels), its z as drawn, and w: 1 it is there (0.95: at the rim of something nearer; 2: and moves by itself),
// 0.5 it is hidden there or past the edge: then xy leads to the game's own frame (scenes[0]), which has it. Below 0: of what the camera follows.
RWTexture2D<uint> nearest : register(u0); // (the lower half: as drawn)
RWTexture2D<float4> dst : register(u1);
uint near_key(float z) { return asuint(max(z - z0, 0) + 1e-7); }
float2 on_screen(float4 c) { return c.xy / c.w * float2(0.5,-0.5) + 0.5; }
[numthreads(8,8,1)]
void main(uint3 id : SV_DispatchThreadID)
{
	if (any(id.xy >= uint2(ds))) return;
	const float2 uv = (id.xy + 0.5) / ds;
	const float4 here = float4(uv * float2(2,-2) + float2(-1,1), zbuf[id.xy], 1);
	float4 c = here;
	float2 drawn = uv, own = 0;
	if (part > 0)
	{
		// (What moves by itself, the car too, has gone its share of that: what is left of its motion without the camera's.)
		const uint follows = held[id.xy] > 0.0 ? 1 : 0;
		const float2 by = motion[id.xy].xy * motionScale;
		c = mul(here, fromNewest[follows]);
		if (c.w < 0.02) return;
		drawn = uv + by * part;
		const float4 was = mul(here, toBefore[follows]);
		if (was.w > 0.02)
		{
			own = uv + by - on_screen(was);
			if (any(abs(own) > 0.2)) own = 0;
		}
	}
#if PASS == 14
	else
	{
		const float4 was = mul(here, toBefore[0]);
		if (was.w > 0.02) own = uv + motion[id.xy].xy * motionScale - on_screen(was);
	}
#endif
#if PASS == 12
	const float2 at = drawn * ds - 0.5;
	const uint key = near_key(c.z / c.w);
	const int2 low = int2(0, int(ds.y));
#else
	const float4 seen = mul(c, toAimed);
	if (seen.w < 0.02) return;
	const float2 to = (on_screen(seen) + own * part - 0.5) / level + 0.5, at = to * ds - 0.5;
	const uint key = near_key(seen.z / seen.w);
	const int2 low = 0;
#endif
	if (!all(abs(at) < 16384)) return;
	const int2 corner = int2(floor(at));
#if PASS == 14
	float there = 1;
	if (part > 0)
	{
		const float front = asfloat(nearest[int2(clamp(drawn * ds, 0, ds - 1)) + int2(0, int(ds.y))]), mine = max(c.z / c.w - z0, 0);
		if (any(abs(drawn - 0.5) > 0.5 - 0.75 / ds) || front > mine * 1.15 + nearZ * 0.0005) there = 0.5;
	}
	// (0.95: beside something nearer, whose colours are in it.)
	if (there > 0.9)
	{
		const float lot = max(here.z - z0, 0) * 1.25 + nearZ * 0.001;
		float front_of = 0;
		[unroll] for (int n = 0; n < 8; n++)
		{
			const int2 by = int2(n & 1 ? 1 : -1, 0) * (n & 4 ? 2 : 1);
			front_of = max(front_of, zbuf[clamp(int2(id.xy) + (n & 2 ? by.yx : by), 0, int2(ds) - 1)]);
		}
		if (front_of - z0 > lot) there = 0.95;
		// (2: it moves by itself, by more than 3 pixels a frame. The frames before have it elsewhere.)
		else if (held[id.xy] <= 0.0 && dot(own * ds, own * ds) > 9) there = 2;
	}
	const float4 tell = float4(((there > 0.9 ? drawn : uv) - to) * ds, c.z / c.w, held[id.xy] > 0.0 ? -there : there);
#endif
	[unroll] for (int k = 0; k < 4; k++)
	{
		const int2 q = corner + int2(k & 1, k >> 1);
		if (any(q < 0) || any(q >= int2(ds))) continue;
#if PASS == 14
		if (nearest[q] == key) dst[q] = tell;
#else
		InterlockedMax(nearest[q + low], key);
#endif
	}
}
#else
RWTexture2D<float4> dst : register(u0);
float2 smooth_field(float2 uv) // (a cubic spline through four samples: no edge between cells)
{
	float2 pos = uv*cells-0.5, f=frac(pos), b=floor(pos)+0.5, a=1-f;
	float2 w0=a*a*a/6, w3=f*f*f/6;
	float2 w1=(4-6*f*f+3*f*f*f)/6, w2=1-w0-w1-w3;
	float2 left=(b-w0/(w0+w1))/cells;
	float2 right=(b+1+w3/(w2+w3))/cells;
	float2 t=w2+w3;
	return lerp(lerp(field.SampleLevel(linearClamp,left,0),field.SampleLevel(linearClamp,float2(right.x,left.y),0),t.x),
	            lerp(field.SampleLevel(linearClamp,float2(left.x,right.y),0),field.SampleLevel(linearClamp,right,0),t.x),t.y);
}
float3 decode(float3 c){return sdr>0 ? (c<=0.04045 ? c/12.92 : pow(max((c+0.055)/1.055,0),2.4)) : c;}
float3 encode(float3 c){return sdr>0 ? (c<=0.0031308 ? c*12.92 : 1.055*pow(max(c,1e-6),1.0/2.4)-0.055) : c;}
float4 sharp4(Texture2D<float4> src,float2 at)
{
	const float2 middle=floor(at-0.5)+0.5, f=at-middle;
	const float2 w0=f*(-0.5+f*(1.0-0.5*f)), w1=1.0+f*f*(-2.5+1.5*f), w2=f*(0.5+f*(2.0-1.5*f)), w3=f*f*(-0.5+0.5*f);
	const float2 w12=w1+w2, p0=(middle-1.0)/size, p12=(middle+w2/w12)/size, p3=(middle+2.0)/size;
	const float4 c=src.SampleLevel(linearClamp,p12,0);
	const float4 u=src.SampleLevel(linearClamp,float2(p12.x,p0.y),0), l=src.SampleLevel(linearClamp,float2(p0.x,p12.y),0);
	const float4 r=src.SampleLevel(linearClamp,float2(p3.x,p12.y),0), d=src.SampleLevel(linearClamp,float2(p12.x,p3.y),0);
	const float wc=w12.x*w12.y, wu=w12.x*w0.y, wl=w0.x*w12.y, wr=w3.x*w12.y, wd=w12.x*w3.y;
	const float4 sum=(c*wc+u*wu+l*wl+r*wr+d*wd)/(wc+wu+wl+wr+wd);
	return clamp(sum,min(c,min(min(u,l),min(r,d))),max(c,max(max(u,l),max(r,d))));
}
// (`held` is this picture's own here: 1 held, 0.7 glass.)
bool pane(float2 uv)
{
	if (any(uv<=0)||any(uv>=1)) return false;
	const float is=held[int2(uv*ds)];
	return is>0.4&&is<0.9;
}
// Preserve bright emissive markings on either end of the sampling path.
float marking(float3 c)
{
	const float peak=max(c.r,max(c.g,c.b));
	return max(smoothstep(0.76,0.86,peak),smoothstep(0.36,0.48,peak-min(c.r,min(c.g,c.b)))*smoothstep(0.45,0.64,peak));
}
float3 sharp(float2 at) { return sharp4(src,at).rgb; }
static const float EDGE = 0.25;
// Refine low-resolution coverage against the actual FSR picture. At a
// silhouette, the source RGB already includes the old background. Estimate
// its contribution along the mask normal so we can replace it exactly once.
float matte(float2 uv,float3 pixel,float m,out float3 remove)
{
	remove=0;
	[branch] if (m<=0.002 || m>=0.995) return step(0.5,m);
	const float2 dx=float2(1.25/ds.x,0),dy=float2(0,1.25/ds.y);
	float2 g=float2(mask.SampleLevel(linearClamp,uv+dx,0)-mask.SampleLevel(linearClamp,uv-dx,0),
	                mask.SampleLevel(linearClamp,uv+dy,0)-mask.SampleLevel(linearClamp,uv-dy,0));
	const float weight=smoothstep(0.22,0.78,length(g));
	const float2 n=g*rsqrt(max(dot(g,g),1e-6))/ds;
	const float base=smoothstep(0.23,0.80,m);
	const float2 a=uv+n*2.6, b=uv-n*2.6;
	const float confidence=weight*smoothstep(0.72,0.96,mask.SampleLevel(linearClamp,a,0))*
		(1-smoothstep(0.02,0.18,mask.SampleLevel(linearClamp,b,0)));
	const float3 front=src.SampleLevel(linearClamp,a,0).rgb;
	const float3 behind=src.SampleLevel(linearClamp,b,0).rgb;
	const float3 span=front-behind;
	const float contrast=dot(span,span);
	const float alpha=saturate(dot(pixel-behind,span)/max(contrast,1e-6));
	const float3 residue=pixel-lerp(behind,front,alpha);
	const float fit=confidence*smoothstep(0.001,0.022,contrast)*(1-smoothstep(0.001,0.02,dot(residue,residue)));
	const float opacity=lerp(base,smoothstep(0.08,0.92,alpha),fit);
	remove=fit*opacity*(1-opacity)*span;
	return opacity;
}
// What is at this place as another frame shows it. Its depth there is not known beforehand: that frame tells it, and where
// the place comes to lie in it follows from that. (b: 1 where it is to be had.)
float4 from_other(Texture2D<float4> its, Texture2D<float> its_depth, Texture2D<float> its_held, float4x4 to, float2 ndc, float z)
{
	float2 at = 0;
	// (A car's inside goes along: only the head turned in it.)
	const bool in_car = facts[38] > 0;
	bool inside_it = false;
	if (in_car)
	{
		const float4 q = mul(float4(ndc, z0, 1), to);
		at = q.xy / max(q.w, 0.2) * float2(0.5,-0.5) + 0.5;
		if (q.w < 0.2 || any(abs(at - 0.5) > 0.5)) return 0; // (and what it shows there of the street may have the car before it)
		inside_it = its_depth[min(int2(at * ds), int2(ds) - 1)] - z0 > nearZ / 2.5;
	}
	[loop] for (int i = 0; i < 4 && !inside_it; i++)
	{
		const float4 q = mul(float4(ndc, z, 1), to);
		if (q.w < 0.2) return 0;
		at = q.xy / q.w * float2(0.5,-0.5) + 0.5;
		if (any(abs(at - 0.5) > 0.5)) return 0;
		z = max(z + its_depth[min(int2(at * ds), int2(ds) - 1)] - q.z / q.w, z0);
		if (i < 3) continue;
		// (Not settled: what it shows there is something else, that stood before the place.)
		const float4 then = mul(float4(ndc, z, 1), to);
		if (then.w < 0.2 || any(abs(then.xy / then.w * float2(0.5,-0.5) + 0.5 - at) * ds > 3)) return 0;
	}
	if (in_car && !inside_it && its_depth[min(int2(at * ds), int2(ds) - 1)] - z0 > nearZ / 2.5) return 0;
	const float2 r = 3.5 / ds;
	if (any(abs(at - 0.5) > 0.5 - r * 0.5)) return 0;
	if (its_held.SampleLevel(linearClamp, at + r * float2(1,1), 0) + its_held.SampleLevel(linearClamp, at + r * float2(-1,1), 0) +
		its_held.SampleLevel(linearClamp, at + r * float2(1,-1), 0) + its_held.SampleLevel(linearClamp, at + r * float2(-1,-1), 0) +
		its_held.SampleLevel(linearClamp, at, 0) > 0.01) return 0;
	return float4(its.SampleLevel(linearClamp, at, 0).rgb, 1);
}
// Is this place in an opening of what is held (a sight's ring, glass or none)? What is seen through one can have another tint
// than what is seen past it, so the two are not mixed. (In each cell: 0 held, 1 not in one, 2 in one.)
float opening(float2 uv)
{
	const uint2 n = across_at(0);
	const float2 pos = saturate(uv) * size / CELL - 0.5, f = frac(pos);
	const int2 c = int2(floor(pos));
	float2 sum = 0;
	[unroll] for (uint k = 0; k < 4; k++)
	{
		const uint2 side = uint2(k & 1, k >> 1), q = uint2(clamp(c + int2(side), 0, int2(n) - 1));
		const float is = cellsOf[(q.y * n.x + q.x) * EACH + KIND].z;
		if (is > 0.5) sum += (side.x ? f.x : 1 - f.x) * (side.y ? f.y : 1 - f.y) * float2(is - 1, 1);
	}
	return sum.y > 0 ? sum.x / sum.y : 0;
}
// The colour around a place (in pixels), from the cells of its kind.
float3 tone(float2 p, float through)
{
	const uint2 n = across_at(0);
	const float2 pos = p / CELL - 0.5, f = frac(pos);
	const int2 c = int2(floor(pos));
	float4 sum = 0;
	[unroll] for (uint k = 0; k < 4; k++)
	{
		const uint2 side = uint2(k & 1, k >> 1), q = uint2(clamp(c + int2(side), 0, int2(n) - 1));
		const uint cell = (q.y * n.x + q.x) * EACH;
		const float kind = cellsOf[cell + KIND].z;
		sum += ((side.x ? f.x : 1 - f.x) * (side.y ? f.y : 1 - f.y) + 0.001) * (kind < 0.5 ? 0.01 : (kind > 1.5) == (through > 0.5) ? 1 : 0.001) * float4(cellsOf[cell].rgb, 1);
	}
	return sum.rgb / sum.w;
}
// By how much what is seen through an opening differs from what is seen past it, around here: by how the same other frame differs from
// the one and from the other. (Nothing where there is no glass.)
float3 tint(float2 p)
{
	const uint2 n = across_at(SIZES - 2);
	const uint2 q = min(uint2(p / (CELL << (2 * SIZES - 4))), n - 1);
	const uint cell = (start_of(SIZES - 2) + q.y * n.x + q.x) * EACH;
	float4 sum = 0;
	[unroll] for (uint k = 1; k < 6; k++)
	{
		const float4 past = cellsOf[cell + k], in_it = cellsOf[cell + 6 + k];
		if (past.w > 0.5 && in_it.w > 0.5) sum += float4(in_it.rgb - past.rgb, 1);
	}
	return clamp(sum.rgb / max(sum.w, 1), -0.35, 0.35);
}
bool apart(float2 a, float2 b)
{
	// (Nothing held between the two: nothing to tell.)
	if ((reach[int2(min(a * ds, ds - 1) / TILE)] * 255 - 2) * TILE > min(length((b - a) * ds), (FAR - 2) * TILE)) return false;
	return abs(opening(a) - opening(b)) > 0.5;
}
float3 look_at(Texture2D<float4> src, float2 at)
{
	float3 c = 0;
	[unroll] for (uint a = 0; a < 4; a++) c += 0.25 * src.SampleLevel(linearClamp, at + float2((a & 1) ? 1.5 : -1.5, (a & 2) ? 1.5 : -1.5) / size, 0).rgb;
	return c;
}
// The same place in another frame, for one whose depth is known: that frame has to have it at that depth too. (Who walks by, or what
// another picture has in front, says nothing about the light.)
float4 same_in(Texture2D<float4> its, Texture2D<float> its_depth, Texture2D<float> its_held, float4x4 to, float2 ndc, float z)
{
	const bool inside = facts[38] > 0 && z - z0 > nearZ / 2.5; // (a car's inside goes along)
	const float4 q = mul(float4(ndc, inside ? z0 : z, 1), to);
	if (q.w < 0.2) return 0;
	const float2 at = q.xy / q.w * float2(0.5,-0.5) + 0.5;
	if (any(abs(at - 0.5) > 0.5 - 4 / size)) return 0;
	const float there = its_depth.SampleLevel(linearClamp, at, 0) - z0, here = inside ? z - z0 : q.z / q.w - z0;
	if (abs(there - here) > 0.06 * max(there, here) + nearZ / 4000) return 0;
	const float2 r = 3.5 / ds;
	if (its_held.SampleLevel(linearClamp, at + r * float2(1,1), 0) + its_held.SampleLevel(linearClamp, at + r * float2(-1,1), 0) +
		its_held.SampleLevel(linearClamp, at + r * float2(1,-1), 0) + its_held.SampleLevel(linearClamp, at + r * float2(-1,-1), 0) > 0.01) return 0;
	return float4(look_at(its, at), 1);
}
#if PASS == 9
// (A thread for each of the twelve ways out of a cell.)
groupshared uint met[16];
[numthreads(4,4,12)]
void main(uint3 id : SV_DispatchThreadID, uint3 in_group : SV_GroupThreadID)
{
	const uint mine = in_group.y * 4 + in_group.x;
	if (id.z == 0) met[mine] = 0;
	GroupMemoryBarrierWithGroupSync();
	const uint2 n = across_at(0);
	const float2 from = (id.xy * CELL + CELL / 2) / size * ds;
	const bool here = all(id.xy < n) && mask.SampleLevel(linearClamp, from / ds, 0) < 0.5;
	if (here)
	{
		const float2 way = float2(cos(id.z * 0.523599), sin(id.z * 0.523599));
		float t = 2;
		[loop] for (int i = 0; i < 48 && t < 0.4 * ds.y; i++)
		{
			const float2 at = from + way * t;
			if (any(at < 0) || any(at >= ds)) break;
			const float off = reach[int2(at / TILE)] * 255;
			if (off >= 2) { t += (off - 1) * TILE; continue; }
			if (mask.SampleLevel(linearClamp, at / ds, 0) > 0.5) { InterlockedAdd(met[mine], 1); break; }
			t += 6;
		}
	}
	GroupMemoryBarrierWithGroupSync();
	if (id.z == 0 && all(id.xy < n)) cellsOf[(id.y * n.x + id.x) * EACH + KIND] = float4(0, 0, here ? (met[mine] >= 11 ? 2 : 1) : 0, 0);
}
#elif PASS == 6
// What is to be seen of the world in each cell of the picture as it will be, and in the other frames.
[numthreads(8,8,1)]
void main(uint3 id : SV_DispatchThreadID)
{
	const uint2 n = across_at(0);
	if (any(id.xy >= n)) return;
	float4 sum[6];
	[unroll] for (uint i = 0; i < 6; i++) sum[i] = 0;
	const uint me = (id.y * n.x + id.x) * EACH;
	const float is = cellsOf[me + KIND].z;
	// (Two places to a cell; one in every fourth cell far from what is held and from the picture's edge, where there is nothing to fill.)
	const float2 mid = (id.xy * CELL + CELL / 2) / size;
	const uint many = reach[int2(min(mid * ds, ds - 1) / TILE)] * 255 >= FAR && all(abs(mid - 0.5) < 0.42) ? 1 : 2;
	if (many == 1 && any(id.xy & 1))
	{
		[unroll] for (uint z = 0; z < 6; z++) cellsOf[me + z] = 0;
		return;
	}
	[loop] for (uint t = 0; t < many; t++)
	{
		const float2 uv = min((id.xy * CELL + (many == 1 ? CELL / 2 : t ? CELL * 3 / 4 : CELL / 4)) / size, 1 - 0.5 / size), ndc = uv * float2(2,-2) + float2(-1,1);
		const float4 ray = mul(float4(ndc, z0, 1), toDrawn);
		const float2 at = ray.xy / max(ray.w, 0.2) * float2(0.5,-0.5) + 0.5;
		if (all(abs(at - 0.5) < 0.5 - 2 / size) && mask.SampleLevel(linearClamp, at, 0) < 0.03 && !apart(uv, at))
			sum[0] += float4(look_at(src, at), 1) / many;
		// (The light and the tint belong to the place on the screen: a haze, a sight's glass. So the frames are compared as they
		// are, before the turn. Beside what is held, where the gaps are, that place is always to be seen.)
		if (mask.SampleLevel(linearClamp, uv, 0) >= 0.03) continue;
		const float3 mine = look_at(src, uv);
		if (is > 1.5) sum[0] += float4(mine, 1) * 0.02;
		const float z = zbuf.SampleLevel(linearClamp, uv, 0);
		[unroll] for (uint k = 0; k < 5; k++)
			[branch] if (k < uint(others))
			{
				const float4 its = same_in(scenes[k], depths[k], helds[k], toOther[k], ndc, z);
				if (its.a > 0)
					sum[1 + k] += float4(mine - its.rgb, 1) / many;
			}
	}
	[unroll] for (uint j = 0; j < 6; j++) cellsOf[me + j] = sum[j];
}
#else
// What the picture does not have: from the game's other frames, each with its share and brought to this picture's light. (a: how much.)
#define SOME 3 // (the likeliest of them: the older ones hardly ever have what these do not)
float4 from_others(float2 p, float3 ray)
{
	const uint2 n=across_at(0);
	const float2 pos=p/CELL-0.5, f=frac(pos);
	const int2 c=int2(floor(pos));
	float4 low[1+SOME];
	[unroll] for(uint j=0;j<1+SOME;j++) low[j]=0;
	float all_of=0;
	[unroll] for(uint k=0;k<4;k++)
	{
		const uint2 side=uint2(k&1,k>>1), q=uint2(clamp(c+int2(side),0,int2(n)-1));
		const uint cell=(q.y*n.x+q.x)*EACH;
		const float w=((side.x?f.x:1-f.x)*(side.y?f.y:1-f.y)+0.001)*(cellsOf[cell+KIND].z<0.5 ? 0.01 : 1);
		all_of+=w;
		[unroll] for(uint i=0;i<1+SOME;i++) low[i]+=w*cellsOf[cell+i];
	}
	[unroll] for(uint i=0;i<1+SOME;i++) low[i]/=all_of;
	float3 sum=0;
	float left=1;
	[unroll] for(uint o=0;o<SOME;o++)
		[branch] if(o<uint(others)&&left>0.02)
		{
			const float4 one=from_other(scenes[o],depths[o],helds[o],toOther[o],ray.xy,ray.z);
			const float share=left*one.a;
			sum+=share*saturate(one.rgb+clamp(low[1+o].rgb,-0.35,0.35));
			left-=share;
		}
	return float4(sum,1-left);
}
// What nothing shows: what lies on the gap's farther side, mirrored at its edge (`at`, in the depth's pixels, `t` away along `to`), and
// the softer the deeper in. Nothing that is nearer than `z` by much: what stands before the gap is not what is behind it.
float3 beyond(float2 at, float2 to, float t, float z, float own)
{
	const float2 mid=at+to*(0.8*t+1);
	const float wide=min(0.45*t,60);
	float4 sum=0;
	[loop] for(uint i=0;i<12;i++)
	{
		const float a=i*2.39996, far=sqrt((i+0.5)/12)*wide;
		const float2 q=mid+far*float2(cos(a),sin(a));
		if(any(q<0)||any(q>=ds)) continue;
		const float4 one=places[int2(q)];
		if(abs(one.w)<0.97||one.w*own<0||one.z-z0>(z-z0)*1.4+nearZ*0.002) continue;
		sum+=float4(src.SampleLevel(linearClamp,(q+one.xy)/ds,0).rgb,1);
	}
	if(sum.w>0) return sum.rgb/sum.w;
	return src.SampleLevel(linearClamp,(at+places[int2(clamp(at,0,ds-1))].xy)/ds,0).rgb;
}
// What lies past the picture's edge: the picture mirrored there (`at`, in the depth's pixels), softer the farther out. It goes on from
// the edge without a step. (w 0: only things much nearer than `z` are there.)
float4 past_edge(float2 at,float z)
{
	const float2 in_it=clamp(at,1.5,ds-1.5), over=at-in_it, mid=in_it-over;
	const float wide=min(0.4*length(over),60);
	float4 sum=0;
	[loop] for(uint i=0;i<12;i++)
	{
		const float a=i*2.39996, far=sqrt((i+0.5)/12)*wide;
		const float2 q=mid+far*float2(cos(a),sin(a));
		if(any(q<0)||any(q>=ds)) continue;
		const float near_by=part>0 ? asfloat(drawn_near[int2(q)+int2(0,int(ds.y))]) : zbuf[int2(q)]-z0;
		if(near_by>(z-z0)*1.6+nearZ*0.004) continue;
		sum+=float4(src.SampleLevel(linearClamp,q/ds,0).rgb,1);
	}
	return sum.w>0 ? float4(sum.rgb/sum.w,1) : 0;
}
// The nearest place along `to` that the picture has: with longer and longer steps, and then back to where it begins.
float4 look_along(float2 from,float2 to,float most,out float2 at,out float off)
{
	float4 found=0;
	float t=1, before=0;
	[loop] while(t<most)
	{
		const float2 q=from+to*t;
		if(any(q<0)||any(q>=ds)) break;
		const float4 one=places[int2(q)];
		if(abs(one.w)>=0.97) { found=one; break; }
		before=t; t+=max(1,t*0.2);
	}
	at=from; off=1e6;
	[branch] if(found.w!=0)
	{
		[loop] for(int i=0;i<5&&t-before>1.5;i++)
		{
			const float mid=0.5*(t+before);
			const float4 one=places[int2(from+to*mid)];
			if(abs(one.w)>=0.97) { found=one; t=mid; } else before=mid;
		}
		at=from+to*t; off=t;
	}
	return found;
}
// From outside. (`places` tells for every place in the new view where the picture has what is nearest there.)
float3 from_outside(float2 p, float2 viewUV)
{
	const float2 scale=size/ds, pos=p/scale-0.5, f=frac(pos);
	const int2 c=int2(floor(pos)), most=int2(ds)-1;
	float4 of[4];
	float w[4], front=-1;
	[unroll] for(uint k=0;k<4;k++)
	{
		const uint2 side=uint2(k&1,k>>1);
		of[k]=places[clamp(c+int2(side),0,most)]; of[k].w=abs(of[k].w);
		w[k]=(side.x?f.x:1-f.x)*(side.y?f.y:1-f.y);
		if(of[k].w>0) front=max(front,of[k].z-z0);
	}
	// (Two things at most meet in a pixel: the nearer one, and what is behind. Each goes its own way, and they share the pixel.)
	// (A rim that is no more beside what stands before it has the colours of that still: it counts as missing.)
	bool rim=false, open_by=false;
	[unroll] for(uint m=0;m<4;m++) rim=rim||(of[m].w>0.9&&of[m].w<0.97);
	[branch] if(rim)
		[unroll] for(int b=0;b<8;b++)
		{
			const int2 by=int2(b&1?1:-1,0)*(b&4?3:2);
			open_by=open_by||places[clamp(int2(pos+0.5)+(b&2?by.yx:by),0,most)].w==0;
		}
	float4 fore=0, hind=0, other=0;
	float share_fore=0, share_hind=0, known_z=0, known=0;
	[unroll] for(uint i=0;i<4;i++)
	{
		if(of[i].w<=0) continue;
		known+=w[i]; known_z+=w[i]*of[i].z;
		if(of[i].w<0.9) { if(fresh>0) other+=w[i]*float4(of[i].xyz,1); continue; }
		if(open_by&&of[i].w<0.97) continue;
		if(of[i].z-z0>front*0.85) { fore+=w[i]*float4(of[i].xyz,1); share_fore+=w[i]; }
		else { hind+=w[i]*float4(of[i].xyz,1); share_hind+=w[i]; }
	}
	float3 sum=0;
	float have=0;
	[branch] if(share_fore>0.004) { sum+=share_fore*sharp(p+fore.xy/share_fore*scale); have+=share_fore; }
	[branch] if(share_hind>0.004) { sum+=share_hind*sharp(p+hind.xy/share_hind*scale); have+=share_hind; }
	[branch] if(other.w>0.004) { sum+=other.w*sharp4(scenes[0],p+other.xy/other.w*scale).rgb; have+=other.w; }
	[branch] if(have<0.98)
	{
		// What is missing lies behind: as far off as the farther of its two sides. (Along the turn.)
		const float4 far=mul(float4(viewUV*float2(2,-2)+float2(-1,1),z0,1),toDrawn);
		float2 way=(far.xy/max(far.w,0.2)*float2(0.5,-0.5)+0.5-viewUV)*ds;
		way=dot(way,way)>1e-4 ? normalize(way) : float2(1,0);
		const float2 ways[4]={way,-way,float2(-way.y,way.x),float2(way.y,-way.x)};
		float4 side[4];
		float2 place[4];
		float off[4];
		side[0]=look_along(pos+0.5,ways[0],1200,place[0],off[0]);
		side[1]=look_along(pos+0.5,ways[1],1200,place[1],off[1]);
		const float near_a=side[0].w!=0 ? side[0].z-z0 : 1e6, near_b=side[1].w!=0 ? side[1].z-z0 : 1e6;
		const bool alike=max(near_a,near_b)<min(near_a,near_b)*1.5+nearZ*0.0005;
		// (A hairline in a surface that is seen from farther round than it was drawn.)
		if(alike&&off[0]+off[1]<7)
		{
			const float a=off[1]/(off[0]+off[1]);
			return (sum+(1-have)*sharp(p+lerp(side[1].xy,side[0].xy,a)*scale));
		}
		// (What the camera follows hides only itself in places that lie within it.)
		const bool within=side[0].w<0&&side[1].w<0&&alike&&off[0]+off[1]<40;
		uint it=alike ? (off[0]<off[1] ? 0 : 1) : near_a<near_b ? 0 : 1;
		if(!within)
		{
			if(side[it].w<=0&&side[1-it].w>0) it=1-it;
			// (Across the turn, where that is much nearer.)
			const float within_reach=side[it].w>0 ? (off[it]-8)/3 : 1200;
			side[2]=side[3]=0; off[2]=off[3]=1e6; place[2]=place[3]=pos+0.5;
			[branch] if(within_reach>1)
			{
				side[2]=look_along(pos+0.5,ways[2],within_reach,place[2],off[2]);
				side[3]=look_along(pos+0.5,ways[3],within_reach,place[3],off[3]);
			}
			const uint up=side[2].w>0&&(side[3].w<=0||off[2]<off[3]) ? 2 : 3;
			if(side[up].w>0&&(side[it].w<=0||off[it]>3*off[up]+8)) it=up;
		}
		const float own=side[it].w<0 ? -1 : 1;
		const float z=known>0.5 ? known_z/known : side[it].w!=0 ? side[it].z : z0;
		// (The distance is that of the picture as drawn; the ray is as long as reaches it.)
		const float2 ndc=viewUV*float2(2,-2)+float2(-1,1);
		const float4 a=mul(float4(ndc,0,1),toDrawn), b=mul(float4(0,0,1,0),toDrawn);
		const float by=b.z-z*b.w;
		const float4 q=a+b*(abs(by)>1e-7 ? clamp((z*a.w-a.z)/by,z0,z0+nearZ/0.3) : z);
		float4 fill=0;
		// (A picture between two frames also has what only the one before showed: places where nothing of the newest one is.)
		[branch] if(fresh>0&&side[it].w!=0)
		{
			// (As far from here as what it adjoins: so the two meet without a step.)
			const float2 at=(pos+0.5+side[it].xy)/ds;
			if(all(abs(at-0.5)<0.5-1.5/ds))
			{
				const int2 here=int2(at*ds)+int2(0,int(ds.y));
				const uint any_near=drawn_near[here]|drawn_near[here+int2(2,0)]|drawn_near[here-int2(2,0)]|drawn_near[here+int2(0,int(at.y*ds.y)<int(ds.y)-2?2:0)]|drawn_near[here-int2(0,int(at.y*ds.y)>1?2:0)];
				if(any_near==0) fill=float4(src.SampleLevel(linearClamp,at,0).rgb,1);
			}
		}
		// (Beside what moves by itself not from the older frames: it stood elsewhere then, and would be there in pieces.)
		[branch] if(fill.a<0.98&&side[it].w<1.5) fill=from_others(p,float3(q.xy/max(q.w,0.02),z));
		[branch] if(fill.a<0.98)
		{
			const float2 at=pos+0.5+side[it].xy;
			float4 rest=0;
			[branch] if(side[it].w!=0&&(any(at<=1.5)||any(at>=ds-1.5))) rest=past_edge(at,side[it].z);
			[branch] if(rest.w<=0) rest.rgb=beyond(place[it],ways[it],min(off[it],260),side[it].w!=0 ? side[it].z : z,own);
			fill+=float4((1-fill.a)*rest.rgb,0);
		}
		sum+=(1-have)*fill.rgb;
		have=1;
	}
	return sum/max(have,1e-3);
}
[numthreads(8,8,1)]
void main(uint3 id : SV_DispatchThreadID)
{
	if(any(id.xy>=uint2(size))) return;
	const float2 p=id.xy+0.5, uv=p/size;
	// (On foot and at the wheel the picture only turns. By a smooth depth a post near by would bend with every step. From outside the
	// turn goes around the car: see from_outside. Only the HUD's marks go by the smooth depth there: they must not be torn.)
	// Driving keeps the same margin at all times, at rest too: what is past the picture's edge is mostly in it.
	const float2 viewUV=level<1 ? (uv-0.5)*level+0.5 : uv;
	const float2 smooth=smooth_field(viewUV);
	const float z=z0+smooth.x;
	const float4 ray=mul(float4(viewUV*float2(2,-2)+float2(-1,1),orbit>0 ? z : z0,1),toDrawn);
	const float4 spot=float4(ray.xy/max(ray.w,0.2),0,1); // (where that is in the picture as drawn; with a depth, to look it up elsewhere)
	const float2 turn=(ray.xy/max(ray.w,0.2)*float2(0.5,-0.5)+0.5-uv)*size;
	const float far_off=length(turn);
	float3 colour=src[id.xy].rgb;
#if PASS == 15
	colour=from_outside(p,viewUV);
#else
	[branch] if(far_off>0.01)
	{
		const float m=mask.SampleLevel(linearClamp,uv,0);
		float3 remove=0;
		float stays=smoothstep(0.12,0.5,m);
		stays=matte(uv,colour,m,remove);
		if(stays>=0.999) {}
		else
		{
			// The picture has it, up to what is held and to its own edge; what lies past those is uncovered.
			// Only fill actually occluded samples. A fixed-width search
			// past the endpoint laid old scenery over a visible strip even
			// during subpixel corrections and for motion parallel to a rim.
			const float RIM=3;
			const float2 way=turn/far_off, scale=ds/size;
			const float2 rooms=lerp(p-0.5,size-0.5-p,step(0,way))/max(abs(way),1e-4);
			const float to_edge=min(rooms.x,rooms.y)+RIM;
			// Frame generation can place the visible contour just outside
			// the predicted silhouette. Protect the source footprint only.
			const float2 source=(p+turn)/size;
			float at=mask.SampleLevel(linearClamp,source,0);
			[branch] if(at<0.19 && reach[int2(min(saturate(source)*ds,ds-1)/TILE)]*255<2)
			{
				const float2 r=(part>0 ? 2.75 : 0.75)*smoothstep(0,12,far_off)/ds;
				[unroll] for(int k=0;k<4;k++)
					at=max(at,mask.SampleLevel(linearClamp,source+r*float2((k&1)?1:-1,(k&2)?1:-1),0));
			}
			const float covered=smoothstep(0.003,0.19,at)*smoothstep(0,2.5,far_off);
			const float edge_width=min(18.0,far_off);
			float missing=max(covered,smoothstep(0,edge_width,far_off+RIM+edge_width-to_edge));
			float3 world=0;
			if(missing<1)
				{
					world=sharp(p+turn);
					// (Past the glass there, and through it here, or the other way round.)
					[branch] if(far_off>1&&apart(uv,source)) world=saturate(world+(opening(uv)>opening(source) ? 1 : -1)*tint(p));
				}
			if(missing>0)
			{
				// Every frame that shows it has its share, the likelier ones first: brought to this picture's light, and less of it
				// where it shows the place's surroundings only in part or as something else. The rest is the colour around there.
				const uint2 n=across_at(0);
				const float2 pos=p/CELL-0.5, f=frac(pos);
				const int2 c=int2(floor(pos));
				// (Of the cells around, those that are as this place is: in an opening or not.)
				const float through=opening(uv);
				float4 low[6];
				[unroll] for(uint j=0;j<6;j++) low[j]=0;
				float all_of=0;
				[unroll] for(uint k=0;k<4;k++)
				{
					const uint2 side=uint2(k&1,k>>1), q=uint2(clamp(c+int2(side),0,int2(n)-1));
					const uint cell=(q.y*n.x+q.x)*EACH;
					const float kind=cellsOf[cell+KIND].z;
					const float w=((side.x?f.x:1-f.x)*(side.y?f.y:1-f.y)+0.001)*(kind<0.5 ? 0.01 : (kind>1.5)==(through>0.5) ? 1 : 0.001);
					all_of+=w;
					[unroll] for(uint i=0;i<6;i++) low[i]+=w*cellsOf[cell+i];
				}
				[unroll] for(uint i=0;i<6;i++) low[i]/=all_of;
				float3 sum=0;
				float left=1;
				[unroll] for(uint o=0;o<5;o++)
					[branch] if(o<uint(others)&&left>0.02)
					{
						const float4 one=from_other(scenes[o],depths[o],helds[o],toOther[o],spot.xy,z);
						const float share=left*one.a;
						sum+=share*saturate(one.rgb+clamp(low[1+o].rgb,-0.35,0.35));
						left-=share;
					}
				// (What no frame shows has the colours of the gap's far side, where the picture ends, drawn over it; further in those of
				// all around. And its grain, where there is no more than that: whole things would be there twice.)
				float3 rest=0;
				[branch] if(left>0.02)
				{
					const float over=max(0,-(to_edge-RIM-far_off));
					float gap=over;
					[branch] if(over<=0)
					{
						const float most=min(far_off,400), stride=max(most/24,2);
						[loop] for(float g=0;g<most;g+=stride) { gap=g; if(mask.SampleLevel(linearClamp,(p+turn-way*g)/size,0)<EDGE) break; }
					}
					const float2 back=p-way*(gap+12);
					rest=lerp(tone(back,through),low[0].rgb,smoothstep(40,260,gap));
					const float2 grain=p+turn-way*(2*gap+14); // (mirrored: the same all along the gap it would be streaks)
					float3 around=0, least=1, highest=0;
					[unroll] for(uint g=0;g<8;g++)
					{
						const float3 one=src.SampleLevel(linearClamp,(grain+(g<4?6:14)*float2(cos(g*1.5708+(g<4?0:0.785)),sin(g*1.5708+(g<4?0:0.785))))/size,0).rgb;
						around+=one/8; least=min(least,one); highest=max(highest,one);
					}
					const float3 span=highest-least;
					rest=saturate(rest+(src.SampleLevel(linearClamp,grain/size,0).rgb-around)*(1-smoothstep(0.06,0.16,max(span.r,max(span.g,span.b)))));
				}
				world=lerp(world,sum+left*rest,missing);
			}
			// What shines on the glass itself stays. (Told from what shines behind it by the frame before.)
			[branch] if(others>0&&(pane(uv)||pane(source)))
			{
				const float2 stuck=part>0 ? uv-part*carried.SampleLevel(linearClamp,uv,0).xy : uv+carried.SampleLevel(linearClamp,uv,0).xy;
				const float4 q=mul(float4(uv*float2(2,-2)+float2(-1,1),zbuf.SampleLevel(linearClamp,uv,0),1),toOther[0]);
				const float2 gone=q.xy/max(q.w,0.2)*float2(0.5,-0.5)+0.5;
				const float3 on_it=abs(colour-scenes[0].SampleLevel(linearClamp,stuck,0).rgb), behind=abs(colour-scenes[0].SampleLevel(linearClamp,gone,0).rgb);
				const float sure=pane(uv) ? marking(colour)*smoothstep(0.05,0.2,dot(behind-on_it,1)) : 0;
				world=lerp(world,colour,sure);
			}
			colour=lerp(world,colour,stays)+remove*smoothstep(0,2,far_off);
		}
	}
#endif
	// The HUD. (`layer` has the game's frame under it, mixed in linear light: taken off, and this picture put there.)
	const float4 layer=ui[id.xy];
	const float3 old=base[id.xy].rgb;
	float3 lit=decode(colour);
	bool any_hud=false, here_goes=false;
	if(hud>0)
	{
		uint cw,ch; goes.GetDimensions(cw,ch);
		const float2 cw_h=float2(cw,ch);
		// (A mark is as far off as what is around it, as a guess, and 20 m at the least: halfway between two frames it then
		// stands where the world under it does, and does not step to and fro.)
		const float4 q=mul(float4(spot.xy,min(z,z0+nearZ/20),1),toHud);
		const float2 there=q.xy/max(q.w,0.2)*float2(0.5,-0.5)+0.5;
		here_goes=goes[int2(uv*cw_h)]>0.7;
		if(all(there>=0)&&all(there<1)&&goes[int2(there*cw_h)]>0.7)
		{
			// (Resampled as it is, thin lettering goes soft and sharp by turns as it moves by parts of a pixel.)
			const float4 with=sharp4(ui,there*size);
			float4 one=float4(max(decode(with.rgb)-(1-with.a)*decode(sharp4(base,there*size).rgb),0),with.a);
			if(known[int2(there*cw_h*2)].y>=0.5)
			{
				float4 under=look.SampleLevel(linearClamp,there,0);
				under.rgb=decode(under.rgb);
				const float a=saturate(1-(1-one.a)/max(1-under.a,0.02));
				one=a<0.06 ? 0 : float4(max(one.rgb-(1-a)*under.rgb,0),a);
			}
			if(any(one>0)) { lit=lit*(1-one.a)+one.rgb; any_hud=true; }
		}
		if(here_goes&&known[int2(uv*cw_h*2)].y>=0.5)
		{
			const float4 under=look[id.xy];
			lit=lit*(1-under.a)+decode(under.rgb);
			any_hud=true;
		}
	}
	if(!here_goes&&(layer.a>0||any(abs(layer.rgb-old)>0.006)))
	{
		if(layer.a>=1) { lit=0; colour=layer.rgb; any_hud=false; }
		else { lit=max(lit*(1-layer.a)+decode(layer.rgb)-(1-layer.a)*decode(old),0); any_hud=true; }
	}
	if(any_hud) colour=sdr>0 ? saturate(encode(lit)) : encode(lit);
	dst[id.xy]=float4(colour,1);
}
#endif
#endif
)";
	bool texture(Own &to, UINT w, UINT h, DXGI_FORMAT format)
	{
		if (to.it) old.push_back(to.it);
		to = {};
		const D3D12_RESOURCE_DESC desc={D3D12_RESOURCE_DIMENSION_TEXTURE2D,0,w,h,1,1,format,{1,0},D3D12_TEXTURE_LAYOUT_UNKNOWN,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS};
		const D3D12_HEAP_PROPERTIES props={D3D12_HEAP_TYPE_DEFAULT};
		return SUCCEEDED(owner->CreateCommittedResource(&props,D3D12_HEAP_FLAG_NONE,&desc,READ,nullptr,IID_PPV_ARGS(&to.it)));
	}
	static void turn(ID3D12GraphicsCommandList *list, Own &one, D3D12_RESOURCE_STATES to)
	{
		if (one.state == to) return;
		D3D12_RESOURCE_BARRIER b={};
		b.Transition={one.it.Get(),D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,one.state,to};
		list->ResourceBarrier(1,&b);
		one.state=to;
	}
public:
	bool init(ID3D12Device *d, std::string &error)
	{
		owner = d;
		D3D12_DESCRIPTOR_RANGE ranges[2]={{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,SRVS,0,0,0},{D3D12_DESCRIPTOR_RANGE_TYPE_UAV,UAVS,0,0,SRVS}};
		D3D12_ROOT_PARAMETER p[5]={};
		p[4].ParameterType=D3D12_ROOT_PARAMETER_TYPE_UAV;
		p[4].Descriptor.ShaderRegister=2;
		p[3].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;
		p[3].Descriptor.ShaderRegister=2;
		p[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
		p[0].DescriptorTable={2,ranges};
		p[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;
		p[2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
		p[2].Constants={1,0,NUMBERS};
		D3D12_STATIC_SAMPLER_DESC sampler={};
		sampler.Filter=D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
		sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
		sampler.ComparisonFunc=D3D12_COMPARISON_FUNC_ALWAYS;
		sampler.MaxAnisotropy=1;
		D3D12_ROOT_SIGNATURE_DESC desc={5,p,1,&sampler,D3D12_ROOT_SIGNATURE_FLAG_NONE};
		Ptr<ID3DBlob> blob,errors;
		if(FAILED(D3D12SerializeRootSignature(&desc,D3D_ROOT_SIGNATURE_VERSION_1,&blob,&errors)) ||
		   FAILED(d->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),IID_PPV_ARGS(&root)))) return false;
		for(int i=0;i<PASSES;i++)
		{
			const std::string number=std::to_string(i), cell=std::to_string(CELL), sizes=std::to_string(LEVELS);
			const D3D_SHADER_MACRO macros[]={{"PASS",number.c_str()},{"CELL",cell.c_str()},{"SIZES",sizes.c_str()},{nullptr,nullptr}};
			Ptr<ID3DBlob> code;
			if(FAILED(D3DCompile(source,sizeof(source)-1,"LateScene",macros,nullptr,"main","cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&errors)))
			{
				if(errors) error=static_cast<const char*>(errors->GetBufferPointer());
				return false;
			}
			D3D12_COMPUTE_PIPELINE_STATE_DESC state={};
			state.pRootSignature=root.Get();
			state.CS={code->GetBufferPointer(),code->GetBufferSize()};
			if(FAILED(d->CreateComputePipelineState(&state,IID_PPV_ARGS(&pipelines[i])))) return false;
		}
		D3D12_DESCRIPTOR_HEAP_DESC views={D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,VIEWS*PASSES*SLOTS,D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
		stride=d->GetDescriptorHandleIncrementSize(views.Type);
		const D3D12_RESOURCE_DESC bytes={D3D12_RESOURCE_DIMENSION_BUFFER,0,MAP*SLOTS,1,1,1,DXGI_FORMAT_UNKNOWN,{1,0},D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
		const D3D12_HEAP_PROPERTIES upload={D3D12_HEAP_TYPE_UPLOAD};
		if(FAILED(d->CreateCommittedResource(&upload,D3D12_HEAP_FLAG_NONE,&bytes,D3D12_RESOURCE_STATE_GENERIC_READ,nullptr,IID_PPV_ARGS(&numbers))) ||
		   FAILED(numbers->Map(0,nullptr,reinterpret_cast<void**>(&map)))) return false;
		return texture(field,64,36,DXGI_FORMAT_R32G32_FLOAT) && SUCCEEDED(d->CreateDescriptorHeap(&views,IID_PPV_ARGS(&heap)));
	}

	// All of it readable by compute shaders, but `output` (UNORDERED_ACCESS). The callers fence each slot.
	struct Other { ID3D12Resource *scene = nullptr, *depth = nullptr, *held = nullptr; float to[16]; }; // (`to`: from the picture's camera to its)
	struct Picture
	{
		Other others[OTHERS];
		int count = 0;
		ID3D12Resource *scene = nullptr, *ui = nullptr, *base = nullptr, *depth = nullptr, *output = nullptr;
		ID3D12Resource *held = nullptr, *carried = nullptr;                   // RealWarp's, of the game's frame
		ID3D12Resource *facts = nullptr;                                      // RealWarp's
		ID3D12Resource *goes = nullptr, *known = nullptr, *look = nullptr;    // (null: all of the HUD stays)
		const float *clip = nullptr, *toHud = nullptr;                        // the lens; from the picture's camera to the HUD's
		bool drive = false;
		// (From outside: the game's motion and its scale to shares of the picture, and for a picture between two frames how the game's
		// frame lies to it and to the one before: see `Others` in the shader.)
		ID3D12Resource *motion = nullptr;
		float motionScale[2] = {}, fromNewest[2][16] = {}, toBefore[2][16] = {};
		float orbit = 0;                                                      // from outside: how far off it is what the view turns around
		float part = 0;                                                       // how far back to the frame before: 0.5 halfway
	};
	// How the game's frame (`now`) and the one before it (`then`) lie to a picture between them, whose camera is `view` at `at`.
	// `follows`: how far what the camera follows went from the one to the other. All of these are cameras at the origin, and where they stood.
	static void between(Picture &to, const float *now_view, const float *now_clip, const double now_at[3], const float *then_view, const float *then_clip,
		const double then_at[3], const float *view, const float *clip, const double at[3], const double follows[3])
	{
		const auto from_now=[&](float out[16], const float *its_view, const float *its_clip, const double *its_at, double went)
		{
			float moved[16], both[32];
			std::copy(its_view,its_view+16,moved);
			for (int c=0;c<3;c++)
			{
				double s=0;
				for (int j=0;j<3;j++) s+=(now_at[j]-its_at[j]-went*follows[j])*its_view[4*j+c];
				moved[12+c]=float(its_view[12+c]+s);
			}
			Latewarp::buildMatrixBuffer(both,now_view,now_clip,moved,its_clip);
			std::copy(both,both+16,out);
		};
		for (int i=0;i<2;i++)
		{
			from_now(to.fromNewest[i],view,clip,at,i*to.part);
			from_now(to.toBefore[i],then_view,then_clip,then_at,i);
		}
	}
	bool draw(ID3D12GraphicsCommandList *list, UINT slot, D3D12_GPU_VIRTUAL_ADDRESS camera, const Picture &in)
	{
		const auto sz=in.scene->GetDesc(), ds=in.depth->GetDesc();
		const UINT w=UINT(ds.Width), h=ds.Height, tw=(w+7)/8, th=(h+7)/8;
		if (made_for[0]!=w || made_for[1]!=h)
		{
			made_for[0]=made_for[1]=0;
			if (!texture(spread,w,h,DXGI_FORMAT_R8_UNORM) || !texture(mask,w,h,DXGI_FORMAT_R8_UNORM) || !texture(tiles,tw,th,DXGI_FORMAT_R8_UNORM) ||
				!texture(across,tw,th,DXGI_FORMAT_R8_UNORM) || !texture(reach,tw,th,DXGI_FORMAT_R8_UNORM)) return false;
			made_for[0]=w; made_for[1]=h;
		}
		if (cells_for[0]!=UINT(sz.Width) || cells_for[1]!=sz.Height)
		{
			if (cells) old.push_back(cells);
			cells.Reset();
			UINT64 many=0;
			for (UINT l=0,x=(UINT(sz.Width)+CELL-1)/CELL,y=(sz.Height+CELL-1)/CELL;l<LEVELS;l++,x=(x+3)/4,y=(y+3)/4) many+=x*y;
			const D3D12_RESOURCE_DESC bytes={D3D12_RESOURCE_DIMENSION_BUFFER,0,many*208+16,1,1,1,DXGI_FORMAT_UNKNOWN,{1,0},D3D12_TEXTURE_LAYOUT_ROW_MAJOR,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS};
			const D3D12_HEAP_PROPERTIES props={D3D12_HEAP_TYPE_DEFAULT};
			cells_for[0]=cells_for[1]=0;
			if (FAILED(owner->CreateCommittedResource(&props,D3D12_HEAP_FLAG_NONE,&bytes,D3D12_RESOURCE_STATE_COMMON,nullptr,IID_PPV_ARGS(&cells)))) return false;
			cells_for[0]=UINT(sz.Width); cells_for[1]=sz.Height;
		}
		float params[NUMBERS]={};
		std::copy(in.toHud,in.toHud+16,params);
		const bool hud=in.goes && in.known && in.look;
		const float rest[]={float(sz.Width),float(sz.Height),float(w),float(h),in.clip[10],in.clip[14],in.orbit>0?in.clip[14]/in.orbit:0.f,
			sz.Format==DXGI_FORMAT_R8G8B8A8_UNORM || sz.Format==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ? 1.f:0.f,in.part,hud?1.f:0.f,float(in.count)};
		std::copy(rest,rest+11,params+16);
		params[27] = in.drive ? 1.f : 0.f; // GRID, before pyramid levels
		params[28] = in.motionScale[0]; params[29] = in.motionScale[1];
		params[30] = in.part > 0 && in.motion && in.count ? 1.f : 0.f; // (the first of the others is the game's own newest then)
		float *const matrices=reinterpret_cast<float*>(map+MAP*(slot%SLOTS));
		for (int i=0;i<in.count;i++) std::copy(in.others[i].to,in.others[i].to+16,matrices+16*i);
		std::copy(in.fromNewest[0],in.fromNewest[0]+32,matrices+16*OTHERS);
		std::copy(in.toBefore[0],in.toBefore[0]+32,matrices+16*(OTHERS+2));
		ID3D12DescriptorHeap *heaps[]={heap.Get()};
		list->SetDescriptorHeaps(1,heaps);
		list->SetComputeRootSignature(root.Get());
		list->SetComputeRootConstantBufferView(1,camera);
		list->SetComputeRoot32BitConstants(2,NUMBERS,params,0);
		list->SetComputeRootUnorderedAccessView(4,cells->GetGPUVirtualAddress());
		list->SetComputeRootConstantBufferView(3,numbers->GetGPUVirtualAddress()+MAP*(slot%SLOTS));
		const bool between=in.carried && in.part>0; // (and the game's own frame takes what that told of the glass)
		const auto run=[&](Pass pass, ID3D12Resource *held_by, Own *reach_by, Own *to, Own *also, UINT x, UINT y)
		{
			// (From size to size only the cells are looked at.)
			if (pass==PULL || pass==PUSH)
			{
				list->SetPipelineState(pipelines[pass].Get());
				list->Dispatch(x,y,1);
				return;
			}
			if (reach_by) turn(list,*reach_by,READ);
			if (to) turn(list,*to,WRITE);
			if (also) turn(list,*also,WRITE);
			// (Looking at the pictures: the last two, and what tells glass.)
			const bool whole=pass==WARP || pass==WARP_OUTSIDE, last=whole || pass==GATHER || pass==OPEN, places_of=pass>=PLACE_DRAWN && pass<=PLACE, grid=pass==GRID || places_of, tells=pass==SPREAD;
			ID3D12Resource *srv[SRVS]={last||tells?in.scene:nullptr,last?in.ui:nullptr,last?in.base:nullptr,grid||tells||last?in.depth:nullptr,held_by,tells||last?in.carried:nullptr,
				last?mask.it.Get():nullptr,reach_by?reach_by->it.Get():nullptr,last?field.it.Get():nullptr,last&&hud?in.goes:nullptr,last&&hud?in.known:nullptr,last&&hud?in.look:nullptr};
			if (last) srv[12+3*OTHERS]=in.facts;
			if (places_of) srv[13+3*OTHERS]=in.motion;
			if (pass==WARP_OUTSIDE) { srv[14+3*OTHERS]=places.it.Get(); srv[15+3*OTHERS]=nearest.it.Get(); }
			if (tells && in.count>0) srv[12]=in.others[0].scene;
			for (int i=0;last && i<in.count;i++) { srv[12+i]=in.others[i].scene; srv[12+OTHERS+i]=in.others[i].depth; srv[12+2*OTHERS+i]=in.others[i].held; }
			ID3D12Resource *const uav[UAVS]={whole?in.output:to?to->it.Get():nullptr,also?also->it.Get():nullptr};
			auto cpu=heap->GetCPUDescriptorHandleForHeapStart();
			auto gpu=heap->GetGPUDescriptorHandleForHeapStart();
			const SIZE_T off=SIZE_T((slot%SLOTS)*PASSES+pass)*VIEWS*stride;
			cpu.ptr+=off; gpu.ptr+=off;
			for (ID3D12Resource *&one:srv)
			{
				D3D12_SHADER_RESOURCE_VIEW_DESC none={DXGI_FORMAT_R8G8B8A8_UNORM,D3D12_SRV_DIMENSION_TEXTURE2D,D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING};
				none.Texture2D.MipLevels=1;
				const bool ints=&one-srv==12+3*OTHERS;
				if (ints) { none.Format=DXGI_FORMAT_UNKNOWN; none.ViewDimension=D3D12_SRV_DIMENSION_BUFFER; none.Buffer={0,64,4,D3D12_BUFFER_SRV_FLAG_NONE}; }
				owner->CreateShaderResourceView(one,one && !ints?nullptr:&none,cpu);
				cpu.ptr+=stride;
			}
			for (ID3D12Resource *one:uav)
			{
				D3D12_UNORDERED_ACCESS_VIEW_DESC none={DXGI_FORMAT_R8_UNORM,D3D12_UAV_DIMENSION_TEXTURE2D};
				owner->CreateUnorderedAccessView(one,nullptr,one?nullptr:&none,cpu);
				cpu.ptr+=stride;
			}
			list->SetComputeRootDescriptorTable(0,gpu);
			list->SetPipelineState(pipelines[pass].Get());
			list->Dispatch(x,y,1);
		};
		if (between)
		{
			run(CLEAR,nullptr,nullptr,&spread,nullptr,tw,th);
			D3D12_RESOURCE_BARRIER done={};
			done.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;
			done.UAV.pResource=nullptr; // (both the mask and the tally)
			list->ResourceBarrier(1,&done);
			run(SPREAD,in.held,nullptr,&spread,nullptr,tw,th);
			list->ResourceBarrier(1,&done);
			turn(list,spread,READ);
		}
		run(GROW,between?spread.it.Get():in.held,nullptr,&mask,&tiles,tw,th);
		run(ACROSS,nullptr,&tiles,&across,nullptr,(tw+7)/8,(th+7)/8);
		run(DOWN,nullptr,&across,&reach,nullptr,(tw+7)/8,(th+7)/8);
		turn(list,mask,READ);
		run(GRID,mask.it.Get(),nullptr,&field,nullptr,64,36);
		turn(list,field,READ);
		ID3D12Resource *const own_held=between?spread.it.Get():in.held;
		const float viewport = in.drive && in.orbit > 0 ? 0.97f : 1.f;
		if (in.orbit > 0)
		{
			if (places_for[0]!=w || places_for[1]!=h)
			{
				places_for[0]=places_for[1]=0;
				if (!texture(nearest,w,2*h,DXGI_FORMAT_R32_UINT) || !texture(places,w,h,DXGI_FORMAT_R32G32B32A32_FLOAT)) return false;
				places_for[0]=w; places_for[1]=h;
			}
			D3D12_RESOURCE_BARRIER done={};
			done.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;
			const bool halfway=in.part>0 && in.motion;
			const float part=halfway ? in.part : 0.f;
			list->SetComputeRoot32BitConstants(2,1,&viewport,27);
			list->SetComputeRoot32BitConstants(2,1,&part,24);
			run(WIPE,nullptr,nullptr,&nearest,&places,tw,(2*h+7)/8);
			list->ResourceBarrier(1,&done);
			if (halfway)
			{
				run(PLACE_DRAWN,in.held,nullptr,&nearest,&places,tw,th);
				list->ResourceBarrier(1,&done);
			}
			run(PLACE_NEAREST,in.held,nullptr,&nearest,&places,tw,th);
			list->ResourceBarrier(1,&done);
			run(PLACE,in.held,nullptr,&nearest,&places,tw,th);
			turn(list,places,READ);
			turn(list,nearest,READ);
			list->SetComputeRoot32BitConstants(2,1,&in.part,24);
		}
		{
			D3D12_RESOURCE_BARRIER done={};
			done.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;
			done.UAV.pResource=cells.Get();
			const UINT cw=(UINT(sz.Width)+CELL-1)/CELL, ch=(sz.Height+CELL-1)/CELL;
			run(OPEN,own_held,&reach,nullptr,nullptr,(cw+3)/4,(ch+3)/4);
			list->ResourceBarrier(1,&done);
			run(GATHER,own_held,&reach,nullptr,nullptr,(cw+7)/8,(ch+7)/8);
			list->ResourceBarrier(1,&done);
			for (int l=0;l+1<int(LEVELS);l++)
			{
				const float at=float(l);
				list->SetComputeRoot32BitConstants(2,1,&at,27);
				run(PULL,nullptr,nullptr,nullptr,nullptr,((cw>>(2*l+2))+8)/8,((ch>>(2*l+2))+8)/8);
				list->ResourceBarrier(1,&done);
			}
			for (int l=int(LEVELS)-2;l>=0;l--)
			{
				const float at=float(l);
				list->SetComputeRoot32BitConstants(2,1,&at,27);
				run(PUSH,nullptr,nullptr,nullptr,nullptr,((cw>>(2*l))+8)/8,((ch>>(2*l))+8)/8);
				list->ResourceBarrier(1,&done);
			}
		}
		// WARP has no pyramid level. Reuse that root constant for the
		// fixed driving viewport, leaving all other passes unchanged.
		list->SetComputeRoot32BitConstants(2,1,&viewport,27);
		run(in.orbit>0 ? WARP_OUTSIDE : WARP,own_held,&reach,nullptr,nullptr,UINT(sz.Width+7)/8,(sz.Height+7)/8);
		return true;
	}
};
