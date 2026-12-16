// The warp without NVIDIA: the class latewarp.h describes, done with one D3D12 compute pass of our own.
// It needs neither nvngx_latewarp.dll nor the NGX library. It is not NVIDIA's algorithm and
// was written without its code: only the inputs and the HUD formula described in latewarp.h are shared.
//
// For each pixel of the output the pass looks for the place in the drawn picture that lands there when it is put
// through the two cameras with its own depth. A turn alone needs no depth and is right at once; when the camera has
// moved as well, the line of places it can be is searched for the nearest surface. What was never drawn (past the screen's edge) is mirrored from what
// is next to it, and what was hidden behind something nearer is taken from what is further away.
#include "latewarp.h"
#include <DirectXMath.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace
{
const char SOURCE[] = R"HLSL(
Texture2D<float4> scene : register(t0);  // the picture to warp
Texture2D<float4> shown : register(t1);  // the same with the HUD on it
Texture2D<float4> layer : register(t2);  // the HUD's cover, in alpha
Texture2D<float> depth : register(t3);
Texture2D<float> mask : register(t4);    // above 0: this pixel stays where it is
Texture2D<float4> plate : register(t5);     // what lies behind and around the picture (see renew), times its alpha
Texture2D<float2> plate_near : register(t6); // how near each place of it is; and whether the gun hid it: 1 in this frame, 0.5 in the one before
Texture2D<float4> fresh_scene : register(t7);  // the game's own frames a made picture lies between: the newer one,
Texture2D<float2> motion : register(t8);       // its motion vectors,
Texture2D<float> fresh_mask : register(t9);    // where its gun is (as `mask`),
Texture2D<float4> before_scene : register(t10); // the older one
Texture2D<float> before_mask : register(t11);   // and its gun
Texture2D<float> before_depth : register(t12);
RWTexture2D<float4> result : register(u0);
RWTexture2D<float> cover_now : register(u1);  // the HUD's cover, a quarter the size
RWTexture2D<float> cover_prev : register(u2); // the last warped frame's
RWTexture2D<float> kind_now : register(u3);   // a tile of 32 pixels: above 0 its HUD goes with the world, below 0 it stays
RWTexture2D<float> kind_prev : register(u4);
RWTexture2D<float4> keep : register(u5);
RWTexture2D<float> spread_to : register(u6);
RWTexture2D<uint> fixed_look : register(u7);   // what the HUD that stays looks like, by itself (8 bits each, the cover last)
RWTexture2D<float2> keep_near : register(u8);
RWStructuredBuffer<float4> soft : register(u9); // the plate in cells of 16, its gaps filled in; one after another
RWStructuredBuffer<float4> lanes : register(u10); // what moves how, in cells of 16 (see "Made anew")
SamplerState smooth_clamp : register(s0);
cbuffer cameras : register(b0) { row_major float4x4 to_drawn; row_major float4x4 to_aimed; };
cbuffer how : register(b1) { float2 size; float2 depth_size; float2 mask_size; float hud; float inverted; float exact; float icons; float fresh; float stride; };
cbuffer between : register(b2) { row_major float4x4 to_prev; row_major float4x4 to_plate; uint4 plates; row_major float4x4 to_hud;
	row_major float4x4 to_before; row_major float4x4 to_own; uint4 made; float4 made_how; row_major float4x4 before_made; row_major float4x4 own_made; row_major float4x4 before_own; };
// (to_before: from the newer of the game's two frames to the older. to_own: from this picture's camera to the newer frame's.
// made.x: 1, a made picture, both frames are there; 2, the game's own. y: the motion vectors are. z: the older frame is.
// w: first person. made_how.x: how far this picture is from the newer frame, as a share of the way. yz: the vectors' scale.)
// (plates.x: there is a plate. y: where in `soft` its cells begin. z: where the new one's do. w: the picture is one frame
// generation made.)
// (to_prev: from the camera this frame's HUD was laid out with to the one the last warped frame's was. to_hud: from the
// camera this frame was drawn with to its HUD's: not the same where a frame is drawn ahead of the game's own camera.)


float depth_at(float2 at)
{
	return depth[uint2(clamp(at * depth_size / size, 0.0, depth_size - 1.0))];
}
bool held(float2 at)
{
	return mask_size.x > 0.5 && mask[uint2(clamp(at * mask_size / size, 0.0, mask_size - 1.0))] > 0.0;
}
// (held: what the camera holds is here, or may be: nothing is taken from here. stays_put: it is, and is not moved.)
bool stays_put(float2 at)
{
	return mask_size.x > 0.5 && mask[uint2(clamp(at * mask_size / size, 0.0, mask_size - 1.0))] > 0.75;
}
float2 through(float2 at, float d, float4x4 cameras_to, out bool seen)
{
	float4 c = mul(float4(at.x / size.x * 2.0 - 1.0, 1.0 - at.y / size.y * 2.0, d, 1.0), cameras_to);
	seen = c.w > 1e-6;
	float2 ndc = c.xy / max(c.w, 1e-6);
	return float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5) * size;
}
float nearness(float d)
{
	return inverted > 0.5 ? d : 1.0 - d;
}
// How near what was drawn at a place is. (What is held in place, the gun, is not part of the scene.)
float near_at(float2 at)
{
	return held(at) ? 0.0 : nearness(depth_at(at));
}
float2 place(float2 own, float near)
{
	bool seen;
	return through(own, inverted > 0.5 ? near : 1.0 - near, to_drawn, seen);
}
// The camera moved: what shows at `own` lies somewhere along a line in the drawn picture, one place for each depth.
// Walked from near to far, the first surface met is the one in front.
float2 search(float2 own, float2 far_place, float shift_at_small)
{
	const int STEPS = 24;
	float most = min(0.02 * size.x * 0.07 / max(shift_at_small, 1e-3), 1.0);
	float before = most;
	bool front_before = true, have_fill = false;
	float2 fill = far_place;
	[loop] for (int i = 1; i <= STEPS; i++)
	{
		float now = most * (1.0 - i / float(STEPS));
		float there = near_at(place(own, now));
		bool front = there < now;
		if (!front && front_before)
		{
			float a = before, b = now;
			for (int k = 0; k < 7; k++)
			{
				float m = 0.5 * (a + b);
				if (near_at(place(own, m)) < m)
					a = m;
				else
					b = m;
			}
			float2 at = place(own, b);
			float met = near_at(at);
			// (A surface, and not the side of something the line passes behind.)
			if (met - b <= max(b * 0.04, most / STEPS * 0.1))
				return at;
			if (!have_fill)
			{
				float2 beside = place(own, a);
				float back = near_at(beside);
				float2 better = place(own, back);
				// (What is behind, mirrored at the edge; a few pixels off it, where its colours are not mixed in.)
				if (near_at(better) > back * 1.2 + 1e-6)
				{
					float2 out_of = beside - better;
					float by = length(out_of);
					better = beside + (by > 1e-3 ? out_of / by : 0.0) * (by + 2.0 * max(size.x / depth_size.x, 1.0));
					if (near_at(better) > back * 1.2 + 1e-6)
						better = beside;
				}
				fill = better;
				have_fill = true;
			}
		}
		front_before = front;
		before = now;
	}
	return near_at(far_place) <= 1e-6 ? far_place : fill;
}
float2 mirrored(float2 at)
{
	at = abs(at);
	at = size - abs(size - at);
	return clamp(at, 0.5, size - 0.5);
}
// Catmull-Rom in nine reads, held between the pixels around it so that bright edges do not ring.
float3 sharp_of(Texture2D<float4> from, float2 at)
{
	float2 middle = floor(at - 0.5) + 0.5;
	float2 f = at - middle;
	float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
	float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
	float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
	float2 w3 = f * f * (-0.5 + 0.5 * f);
	float2 w12 = w1 + w2;
	float2 p0 = (middle - 1.0) / size, p12 = (middle + w2 / w12) / size, p3 = (middle + 2.0) / size;
	float3 sum = from.SampleLevel(smooth_clamp, float2(p0.x, p0.y), 0).rgb * (w0.x * w0.y);
	sum += from.SampleLevel(smooth_clamp, float2(p12.x, p0.y), 0).rgb * (w12.x * w0.y);
	sum += from.SampleLevel(smooth_clamp, float2(p3.x, p0.y), 0).rgb * (w3.x * w0.y);
	sum += from.SampleLevel(smooth_clamp, float2(p0.x, p12.y), 0).rgb * (w0.x * w12.y);
	sum += from.SampleLevel(smooth_clamp, float2(p12.x, p12.y), 0).rgb * (w12.x * w12.y);
	sum += from.SampleLevel(smooth_clamp, float2(p3.x, p12.y), 0).rgb * (w3.x * w12.y);
	sum += from.SampleLevel(smooth_clamp, float2(p0.x, p3.y), 0).rgb * (w0.x * w3.y);
	sum += from.SampleLevel(smooth_clamp, float2(p12.x, p3.y), 0).rgb * (w12.x * w3.y);
	sum += from.SampleLevel(smooth_clamp, float2(p3.x, p3.y), 0).rgb * (w3.x * w3.y);
	int2 q = int2(middle), last = int2(size) - 1;
	float3 a = from[clamp(q, 0, last)].rgb, b = from[clamp(q + int2(1, 0), 0, last)].rgb;
	float3 c = from[clamp(q + int2(0, 1), 0, last)].rgb, e = from[clamp(q + int2(1, 1), 0, last)].rgb;
	return clamp(sum, min(min(a, b), min(c, e)), max(max(a, b), max(c, e)));
}
float3 sharp(float2 at) { return sharp_of(scene, at); }

// The plate: one picture of the world without the gun, a little wider than the screen, seen from the newest frame's camera. Each of
// the game's frames is laid into it, and what that frame has not got (behind the gun, past its edges) is carried over from
// the plate before, every place by its own depth: so it stays put while the camera walks, and is one picture and not scraps
// of many. What nobody has seen is filled in softly from what is around it. Made once a frame; each warp only reads it.
static const float2 SPREAD = float2(1.1, 1.1);
// (Past the screen's edge it is drawn together, the more the further off, about evenly by the angle. It was half as wide
// again, to fill the edges from: what a turn goes on to was hardly ever in it. See `pulled`.)
static const float2 TIGHTER = float2(1.5, 2.0);
float2 on_screen(float2 at, float2 whole) // a place in the plate (pixels), as one on the screen (and past its edges)
{
	float2 p = (at / whole * 2.0 - 1.0) * SPREAD, q = max(abs(p) - 1.0, 0.0);
	p = sign(p) * (min(abs(p), 1.0) + q / (1.0 - q * TIGHTER));
	return (p * 0.5 + 0.5) * size;
}
float2 on_plate(float2 at) // and back, 0 to 1
{
	float2 p = at / size * 2.0 - 1.0, e = max(abs(p) - 1.0, 0.0);
	p = sign(p) * (min(abs(p), 1.0) + e / (1.0 + e * TIGHTER));
	return p / SPREAD * 0.5 + 0.5;
}
float4 clip_of(float2 at, float near)
{
	return float4(at.x / size.x * 2.0 - 1.0, 1.0 - at.y / size.y * 2.0, inverted > 0.5 ? near : 1.0 - near, 1.0);
}
// Where in the plate the thing is that is seen at a place (given as clip space of the plate's camera for a nearness): the
// depth there is the plate's, so it is looked up and tried again a few times.
float2 in_plate(float2 at, float4x4 cameras_to, int tries, out float near, out bool seen)
{
	float2 whole;
	plate_near.GetDimensions(whole.x, whole.y);
	float2 uv = 0.5;
	near = 0.0;
	seen = true;
	[loop] for (int i = 0; i < tries; i++)
	{
		float4 c = mul(clip_of(at, near), cameras_to);
		if (c.w < 1e-6)
		{
			seen = false;
			return uv;
		}
		c.xyz /= c.w;
		uv = on_plate(float2(c.x * 0.5 + 0.5, 0.5 - c.y * 0.5) * size);
		if (i + 1 == tries)
			break;
		float is = plate_near[int2(clamp(uv * whole, 0.0, whole - 1.0))].x, thought = nearness(c.z);
		float next = thought > 1e-6 && near > 1e-6 ? near * clamp(is / thought, 0.25, 4.0) : is;
		// (It does not settle at the edge of something near: what is behind it, then.)
		near = i >= 3 ? min(near, next) : next;
	}
	return uv;
}
float3 plate_sharp(float2 uv, float2 whole)
{
	float2 at = uv * whole, middle = floor(at - 0.5) + 0.5, f = at - middle;
	float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f)), w1 = 1.0 + f * f * (-2.5 + 1.5 * f), w2 = f * (0.5 + f * (2.0 - 1.5 * f)), w3 = f * f * (-0.5 + 0.5 * f);
	float2 w12 = w1 + w2, p0 = (middle - 1.0) / whole, p12 = (middle + w2 / w12) / whole, p3 = (middle + 2.0) / whole;
	float3 sum = plate.SampleLevel(smooth_clamp, p12, 0).rgb * (w12.x * w12.y);
	sum += plate.SampleLevel(smooth_clamp, float2(p12.x, p0.y), 0).rgb * (w12.x * w0.y);
	sum += plate.SampleLevel(smooth_clamp, float2(p0.x, p12.y), 0).rgb * (w0.x * w12.y);
	sum += plate.SampleLevel(smooth_clamp, float2(p3.x, p12.y), 0).rgb * (w3.x * w12.y);
	sum += plate.SampleLevel(smooth_clamp, float2(p12.x, p3.y), 0).rgb * (w12.x * w3.y);
	float total = w12.x * w12.y + w12.x * w0.y + w0.x * w12.y + w3.x * w12.y + w12.x * w3.y;
	int2 q = int2(middle), last = int2(whole) - 1;
	float3 a = plate[clamp(q, 0, last)].rgb, b = plate[clamp(q + int2(1, 0), 0, last)].rgb, d = plate[clamp(q + int2(0, 1), 0, last)].rgb, e = plate[clamp(q + int2(1, 1), 0, last)].rgb;
	return clamp(sum / total, min(min(a, b), min(d, e)), max(max(a, b), max(d, e)));
}
bool by_itself(float2 at) // does it go another way than the camera alone makes it? (If the game's motion vectors tell.)
{
	if (made.y == 0 || lanes[8 * 49152].z < 0.5)
		return false;
	bool seen;
	const float d = depth_at(at);
	const float2 by = through(at, d, to_before, seen) - at;
	return seen && nearness(d) > 1e-7 && length(motion[uint2(clamp(at * depth_size / size, 0.0, depth_size - 1.0))] * lanes[8 * 49152].xy - by) > max(6.0, 0.1 * length(by));
}
[numthreads(8, 8, 1)]
void renew(uint3 id : SV_DispatchThreadID)
{
	float2 whole;
	keep.GetDimensions(whole.x, whole.y);
	if (any(id.xy >= uint2(whole)))
		return;
	float2 at = on_screen(float2(id.xy) + 0.5, whole);
	const bool inside = all(at >= 2.0) && all(at < size - 2.0);
	float near = 0.0, hid = 0.0;
	bool seen = false, inside_moves = false;
	float2 uv = 0.5;
	if (inside)
	{
		bool gun = held(at) || held(at + float2(-4.0, 0.0)) || held(at + float2(4.0, 0.0)) || held(at + float2(0.0, -4.0)) || held(at + float2(0.0, 4.0));
		// (Nor what goes its own way, a car: looked up later, it would stand where it no longer is.)
		const bool goes = !gun && by_itself(at);
		if (goes)
			inside_moves = true;
		else if (!gun)
		{
			float2 d = size * SPREAD / whole * 0.25;
			float3 sum = scene.SampleLevel(smooth_clamp, (at - d) / size, 0).rgb + scene.SampleLevel(smooth_clamp, (at + d) / size, 0).rgb +
				scene.SampleLevel(smooth_clamp, (at + float2(d.x, -d.y)) / size, 0).rgb + scene.SampleLevel(smooth_clamp, (at + float2(-d.x, d.y)) / size, 0).rgb;
			keep[id.xy] = float4(sum * 0.25, 1.0);
			near = nearness(depth_at(at));
			// (Was the gun over it in the frame before? Its place there, then.)
			if (plates.x > 0)
			{
				float4 c = mul(clip_of(at, near), to_plate);
				float2 then = on_plate(float2(c.x / c.w * 0.5 + 0.5, 0.5 - c.y / c.w * 0.5) * size);
				if (c.w > 1e-6 && all(then > 0.0) && all(then < 1.0))
					hid = plate_near[int2(then * whole)].y > 0.75 ? 0.5 : 0.0;
			}
			keep_near[id.xy] = float2(near, hid);
			return;
		}
		hid = inside_moves ? 0.0 : 1.0;
	}
	keep[id.xy] = 0.0;
	keep_near[id.xy] = float2(0.0, hid);
	if (plates.x == 0)
		return;
	uv = in_plate(at, to_plate, 6, near, seen);
	float2 room = min(uv, 1.0 - uv) * whole;
	if (!seen || min(room.x, room.y) < 1.5 || plate.SampleLevel(smooth_clamp, uv, 0).a < 0.99)
		return;
	keep[id.xy] = float4(plate_sharp(uv, whole), 1.0);
	keep_near[id.xy] = float2(near, hid);
}
// The plate in cells of 16 (the new one, as t5), and their gaps filled from the cells around them, further and further off.
// (Each step from one half of the working place to the other: `stride` tells which, below 0 the last.)
uint2 cells_of()
{
	float2 whole;
	plate.GetDimensions(whole.x, whole.y);
	return uint2(whole) / 16;
}
static const uint WORK = 49152;
[numthreads(8, 8, 1)]
void gather(uint3 id : SV_DispatchThreadID)
{
	uint2 cells = cells_of();
	if (any(id.xy >= cells))
		return;
	float2 whole;
	plate.GetDimensions(whole.x, whole.y);
	float4 sum = 0.0;
	[loop] for (int i = 0; i < 64; i++)
		sum += plate.SampleLevel(smooth_clamp, (float2(id.xy * 16) + float2(i % 8, i / 8) * 2.0 + 1.0) / whole, 0);
	sum /= 64.0;
	soft[3 * WORK + id.y * cells.x + id.x] = sum.a > 0.1 ? float4(sum.rgb / sum.a, 1.0) : 0.0;
}
[numthreads(8, 8, 1)]
void fill(uint3 id : SV_DispatchThreadID)
{
	uint2 cells = cells_of();
	if (any(id.xy >= cells))
		return;
	const int step = int(stride);
	// (Strides 1, 2, 4, 8, 16, 32, 64, then 1 and 1 again as 128 and 256 to even it out.)
	const uint turn = firstbithigh(uint(step)), from = (3 + (turn & 1)) * WORK, to = turn == 8 ? plates.z : (4 - (turn & 1)) * WORK;
	const int by = step > 64 ? 1 : step;
	float4 mine = soft[from + id.y * cells.x + id.x];
	if (mine.a < 0.99)
	{
		float4 sum = float4(mine.rgb, 1.0) * mine.a * (step > 64 ? 1.0 : 4.0);
		for (int i = 0; i < 9; i++)
		{
			int2 q = int2(id.xy) + (int2(i % 3, i / 3) - 1) * by;
			if (i == 4 || any(q < 0) || any(q >= int2(cells)))
				continue;
			float4 one = soft[from + q.y * cells.x + q.x];
			sum += float4(one.rgb, 1.0) * one.a * ((i & 1) ? 1.0 : 0.7);
		}
		mine = sum.a > 0.0 ? float4(sum.rgb / sum.a, max(mine.a, min(0.5, sum.a * 0.1))) : 0.0;
	}
	soft[to + id.y * cells.x + id.x] = mine;
}
float3 soft_at(float2 uv)
{
	int2 cells = int2(cells_of());
	float2 at = uv * float2(cells), middle = floor(at) + 0.5, f = at - middle;
	float2 w[3] = {0.5 * (0.5 - f) * (0.5 - f), 0.75 - f * f, 0.5 * (0.5 + f) * (0.5 + f)};
	float3 sum = 0.0;
	for (int i = 0; i < 9; i++)
	{
		int2 q = clamp(int2(floor(at)) + int2(i % 3, i / 3) - 1, 0, cells - 1);
		sum += soft[plates.y + q.y * cells.x + q.x].rgb * (w[i % 3].x * w[i / 3].y);
	}
	return sum;
}
// --- Made anew ---------------------------------------------------------------
//
// Frame generation has two frames to make a picture from. What the gun hid in one of them it takes from the other, or from
// anywhere, in blocks of 8 pixels; and with few frames a second the world goes hundreds of pixels from one to the next: then
// the car comes apart too. So, wherever things next to each other do not move alike, and wherever all goes far, its picture is
// not used. The game's newer frame is: each place of the picture is looked up in it, as far back along its own motion as the
// picture is from that frame; what that frame hides is in the older one.
static const uint CELLS = 49152, TOLD = 8 * CELLS, FIRST = TOLD + 16;
static float4 told, told_gun; // (see `check`)
float2 far_then(float2 at) // where a thing far away, seen here in the newer frame, was in the older one
{
	bool seen;
	float2 then = through(at, inverted > 0.5 ? 0.0 : 1.0, to_before, seen);
	return seen ? then : at;
}
bool within(float2 at) { return all(at >= 0.5) && all(at <= size - 0.5); }
float hand_at(Texture2D<float> from, float2 at)
{
	return mask_size.x > 0.5 ? from[uint2(clamp(at * mask_size / size, 0.0, mask_size - 1.0))] : 0.0;
}
bool hand_by(Texture2D<float> from, float2 at) // (with a pixel of the mask around it: the gun's outline is mixed with the world)
{
	return hand_at(from, at + float2(-2.0, -2.0)) > 0.5 || hand_at(from, at + float2(2.0, -2.0)) > 0.5 || hand_at(from, at + float2(-2.0, 2.0)) > 0.5 || hand_at(from, at + float2(2.0, 2.0)) > 0.5;
}
// From a place in the newer frame to where the thing was in the older.
float2 moves(float2 at, bool hand)
{
	if (hand)
		return told.w > 0.5 && hand_at(fresh_mask, at) > 0.95 ? motion[uint2(clamp(at * depth_size / size, 0.0, depth_size - 1.0))] * told.xy : told_gun.xy;
	const float d = depth_at(at);
	if (told.z > 0.5 && nearness(d) > 1e-7)
		return motion[uint2(clamp(at * depth_size / size, 0.0, depth_size - 1.0))] * told.xy;
	bool seen;
	const float2 then = through(at, d, to_before, seen);
	return seen ? then - at : 0.0;
}
// Can the game's motion vectors be gone by? Where nothing but the camera moves they say what the cameras do: they are held
// against that at some two thousand places, in each way they may be meant (either sign, in pixels or as a share). And the
// gun's against its picture in the older frame.
groupshared uint agree[8], asked, speed, guns, gun_x, gun_y, off_moved, off_still;
[numthreads(64, 1, 1)]
void check(uint number : SV_GroupIndex)
{
	if (number == 0)
	{
		for (int k = 0; k < 8; k++)
			agree[k] = 0;
		asked = speed = guns = gun_x = gun_y = off_moved = off_still = 0;
	}
	GroupMemoryBarrierWithGroupSync();
	const float4 last = lanes[TOLD];
	const float2 scales[2] = {made_how.yz * size, size / depth_size};
	[loop] for (uint i = 0; i < 36; i++)
	{
		const uint one = number * 36 + i;
		const float2 at = (float2(one % 64, one / 64) + 0.5) / float2(64.0, 36.0) * size;
		const float2 vector_here = made.y > 0 ? motion[uint2(at * depth_size / size)] : 0.0;
		const float hand = hand_at(fresh_mask, at);
		if (hand > 0.95)
		{
			const float2 by = vector_here * last.xy;
			if (last.z > 0.5 && made.z > 0 && within(at + by))
			{
				const float3 is = fresh_scene.SampleLevel(smooth_clamp, at / size, 0).rgb;
				const float3 a = abs(is - before_scene.SampleLevel(smooth_clamp, (at + by) / size, 0).rgb), b = abs(is - before_scene.SampleLevel(smooth_clamp, at / size, 0).rgb);
				const int2 whole_by = int2(round(clamp(by, -2000.0, 2000.0) * 16.0)) + 65536;
				InterlockedAdd(guns, 1);
				InterlockedAdd(gun_x, uint(whole_by.x));
				InterlockedAdd(gun_y, uint(whole_by.y));
				InterlockedAdd(off_moved, uint(min(dot(a, 1.0 / 3.0), 1.0) * 1000.0));
				InterlockedAdd(off_still, uint(min(dot(b, 1.0 / 3.0), 1.0) * 1000.0));
			}
		}
		else if (hand == 0.0)
		{
			const float d = depth_at(at);
			bool seen;
			const float2 by = through(at, d, to_before, seen) - at;
			const float far_off = length(by);
			if (!seen || far_off > 0.5 * size.x)
				continue;
			InterlockedAdd(speed, uint(far_off * 4.0));
			if (far_off < 3.0 || nearness(d) < 1e-7)
				continue;
			InterlockedAdd(asked, 1);
			for (int k = 0; k < 8; k++)
				if (length(vector_here * scales[k >> 2] * float2((k & 1) ? -1.0 : 1.0, (k & 2) ? -1.0 : 1.0) - by) < max(1.5, 0.06 * far_off))
					InterlockedAdd(agree[k], 1);
		}
	}
	GroupMemoryBarrierWithGroupSync();
	if (number != 0)
		return;
	float4 now = last;
	uint way = min(uint(lanes[TOLD + 2].x), 7);
	[loop] for (uint k = 0; k < 8; k++)
		if (agree[k] > agree[way] + asked / 50)
			way = k;
	if (made.y == 0)
		now = 0.0;
	else if (asked >= 60)
	{
		const float share = float(agree[way]) / float(asked);
		now.xy = scales[way >> 2] * float2((way & 1) ? -1.0 : 1.0, (way & 2) ? -1.0 : 1.0);
		// (Cars and people go their own ways: not all of them have to agree.)
		now.z = share > 0.5 ? 1.0 : share < 0.3 ? 0.0 : last.z;
	}
	now.w = now.z > 0.5 && guns >= 12 && off_moved <= off_still + off_still / 10 + guns * 2 ? 1.0 : 0.0;
	lanes[TOLD] = now;
	const float2 gun_by = now.w > 0.5 ? (float2(gun_x, gun_y) / float(guns) - 65536.0) / 16.0 : 0.0;
	lanes[TOLD + 1] = float4(gun_by, float(speed) / 4.0 / 2304.0, guns);
	lanes[TOLD + 2] = float4(way, agree[way], asked, 1.0);
}
int2 lanes_of() { return int2(ceil(size / 16.0)); }
// Each cell: how unlike its pixels move, how its nearest thing does and how its farthest.
[numthreads(8, 8, 1)]
void lane(uint3 id : SV_DispatchThreadID)
{
	const int2 all_of = lanes_of();
	if (any(int2(id.xy) >= all_of))
		return;
	told = lanes[TOLD];
	told_gun = lanes[TOLD + 1];
	const uint cell = id.y * all_of.x + id.x;
	float4 both = float4(1e6, 1e6, -1e6, -1e6), front = float4(0.0, 0.0, -1.0, 0.0), back = float4(0.0, 0.0, 1e6, 0.0);
	bool hands = false;
	float by_itself = 0.0;
	[loop] for (int i = 0; i < 16; i++)
	{
		const float2 at = float2(id.xy) * 16.0 + float2(i & 3, i >> 2) * 4.0 + 2.0;
		if (any(at >= size))
			continue;
		const bool hand = hand_at(fresh_mask, at) > 0.5;
		const float2 by = moves(at, hand);
		both = float4(min(both.xy, by), max(both.zw, by));
		hands = hands || hand;
		if (hand)
			continue;
		const float near = nearness(depth_at(at));
		if (told.z > 0.5 && (i & 5) == 0)
		{
			bool seen;
			const float2 then = through(at, depth_at(at), to_before, seen);
			if (seen)
				by_itself = max(by_itself, length(then - at - by));
		}
		if (near > front.z)
			front = float4(by, near, 0.0);
		if (near < back.z)
			back = float4(by, near, 0.0);
	}
	lanes[cell] = both;
	lanes[CELLS + cell] = float4(front.xyz, by_itself);
	lanes[2 * CELLS + cell] = float4(back.xyz, hands ? 1.0 : 0.0);
}
// `stride` 0: how far frame generation's picture is to be doubted in each cell, by itself, and the nearest and farthest
// thing near by. 1 and 2: that doubt carried out to the sides, as far as its blocks go.
[numthreads(8, 8, 1)]
void reach(uint3 id : SV_DispatchThreadID)
{
	const int2 all_of = lanes_of(), p = int2(id.xy);
	if (any(p >= all_of))
		return;
	const uint cell = p.y * all_of.x + p.x;
	told = lanes[TOLD];
	told_gun = lanes[TOLD + 1];
	int x, y;
	if (stride > 2.5)
	{
		// What stands still, as near as can be, and comes to lie in this cell of this picture: along the line of its possible
		// places in the newer frame, from near to far. (Where the camera went, what is near comes from far off.)
		float first = 0.0;
		const float4x4 look_own = mul(to_drawn, to_own);
		[loop] for (x = 0; x < 5; x++)
		{
			bool seen;
			const float2 at = min((float2(p) + (x == 4 ? 0.5 : float2((x & 1) ? 0.95 : 0.05, (x >> 1) ? 0.95 : 0.05))) * 16.0, size - 0.5);
			const float2 far_place = through(at, inverted > 0.5 ? 0.0 : 1.0, look_own, seen), near_place = through(at, inverted > 0.5 ? 0.02 : 0.98, look_own, seen);
			const float most = min(0.02 * size.x * 0.15 / max(seen ? length(near_place - far_place) : size.x, 1.0), 0.6);
			[loop] for (y = 0; y < 48; y++)
			{
				const float now = most * (1.0 - y / 48.0);
				if (now <= first)
					break;
				const float2 there = through(at, inverted > 0.5 ? now : 1.0 - now, look_own, seen);
				if (seen && within(there) && nearness(depth_at(there)) >= now && !hand_by(fresh_mask, there))
				{
					first = now;
					break;
				}
			}
		}
		lanes[FIRST + cell] = first;
		return;
	}
	if (stride < 0.5)
	{
		float4 close_by = float4(1e6, 1e6, -1e6, -1e6), front = float4(0.0, 0.0, -1.0, 0.0), back = float4(0.0, 0.0, 1e6, 0.0);
		float hands = 0.0, its_own_way = 0.0;
		[loop] for (y = -3; y <= 3; y++)
			[loop] for (x = -3; x <= 3; x++)
			{
				const int2 q = p + int2(x, y);
				if (any(q < 0) || any(q >= all_of))
					continue;
				const uint its = q.y * all_of.x + q.x;
				const float4 both = lanes[its], f = lanes[CELLS + its], b = lanes[2 * CELLS + its];
				its_own_way = max(its_own_way, f.w);
				if (max(abs(x), abs(y)) <= 1)
					close_by = float4(min(close_by.xy, both.xy), max(close_by.zw, both.zw));
				if (f.z > front.z)
					front = f;
				if (b.z < back.z)
					back = b;
				hands = max(hands, b.w);
			}
		const float most = max(length(close_by.xy), length(close_by.zw));
		float doubt = max(smoothstep(4.0, 12.0, length(close_by.zw - close_by.xy)), smoothstep(40.0, 90.0, most));
		// (What goes its own way, as the car does that the camera swings around, comes apart as a whole.)
		doubt = max(doubt, smoothstep(12.0, 30.0, lanes[CELLS + cell].w));
		// (The camera alone cannot tell how the car goes that it follows.)
		if (told.z < 0.5 && made.w == 0)
			doubt = 0.0;
		lanes[3 * CELLS + cell] = doubt;
		lanes[6 * CELLS + cell] = float4(front.xyz, its_own_way);
		lanes[7 * CELLS + cell] = float4(back.xyz, hands);
		return;
	}
	const float room = (72.0 + 0.6 * min(told_gun.z, 500.0)) / 16.0;
	const bool across = stride < 1.5;
	const int most_off = int(ceil(room));
	float doubt = 0.0;
	[loop] for (x = -most_off; x <= most_off; x++)
	{
		const int2 q = p + (across ? int2(x, 0) : int2(0, x));
		if (any(q < 0) || any(q >= all_of))
			continue;
		doubt = max(doubt, lanes[(across ? 3 : 4) * CELLS + q.y * all_of.x + q.x].x - abs(x) / room);
	}
	lanes[(across ? 4 : 5) * CELLS + cell] = doubt;
}
float doubted(float2 at)
{
	const int2 all_of = lanes_of();
	const float2 c = at / 16.0 - 0.5, f = frac(c);
	const int2 p = int2(floor(c));
	float its[4];
	for (int i = 0; i < 4; i++)
	{
		const int2 q = clamp(p + int2(i & 1, i >> 1), 0, all_of - 1);
		its[i] = lanes[5 * CELLS + q.y * all_of.x + q.x].x;
	}
	return smoothstep(0.0, 0.34, lerp(lerp(its[0], its[1], f.x), lerp(its[2], its[3], f.x), f.y));
}
float4 lane_at(uint which, float2 at)
{
	const int2 all_of = lanes_of(), q = clamp(int2(at / 16.0), 0, all_of - 1);
	return lanes[which * CELLS + q.y * all_of.x + q.x];
}
float3 behind(float2 own);
// The colours beside the outline of something nearer are mixed with its own (and the depth is of half as many pixels): a
// little off it. Only for what is put beside something else than it was.
float2 off_edges(Texture2D<float> from, float2 at)
{
	const float2 step = size / depth_size, cell = clamp(at / step, 1.0, depth_size - 2.0);
	const int2 p = int2(cell);
	const float most = nearness(from[p]) * 1.15 + 1e-6;
	const float l = nearness(from[p - int2(1, 0)]) > most, r = nearness(from[p + int2(1, 0)]) > most, u = nearness(from[p - int2(0, 1)]) > most, d = nearness(from[p + int2(0, 1)]) > most;
	return at + float2(l - r, u - d) * step;
}
// What the newer frame does not show at a place (given as that frame has things far away), from the older one: `hider` is how
// near the thing is that is in the way. Looked up there as the world lies in it, each place by its own depth.
bool from_before(float2 far_place, float2 near_by, float2 look, float4x4 before_look, float2 beside_it, float hider, bool hands, out float3 colour)
{
	colour = 0.0;
	if (made.z == 0)
		return false;
	// (`look`: the place itself; `before_look` goes there from the older frame. `near_by`: where that is in the made picture.)
	const float2 start = far_then(far_place);
	const float4 back = lane_at(7, near_by);
	float2 at = start;
	if (back.z < 1e5)
		at += (1.0 - made_how.x) * (back.xy - (start - far_place));
	bool gone = false;
	// (First the thing itself, from a side the newer frame does not show: from where it was, `beside_it`. Then what is behind.)
	const float2 start_at = at;
	at = beside_it;
	[loop] for (int k = 0; k < 9; k++)
	{
		if (k == 4)
			at = start_at;
		if (!within(at))
		{
			if (k > 3)
				return false;
			k = 3;
			continue;
		}
		const float d = before_depth[uint2(clamp(at * depth_size / size, 0.0, depth_size - 1.0))];
		// (The thing itself, where it was then: what is behind it is looked for further on.)
		const bool in_the_way = (k > 3 || gone) && nearness(d) > hider * 0.9 + 1e-6;
		bool seen;
		const float2 next = at + look - through(at, in_the_way ? (inverted > 0.5 ? 0.0 : 1.0) : d, before_look, seen);
		const bool good = !in_the_way && seen && length(next - at) < 1.5;
		if (good && !gone)
		{
			// (Did it go away since? Then the newer frame has something further off where it would be: not this, what is behind.)
			const float2 since = through(at, d, before_own, seen);
			if (seen && within(since) && !(hands && hand_by(fresh_mask, since)) && nearness(depth_at(since)) < nearness(d) * 0.8)
			{
				gone = true;
				hider = min(hider, nearness(d));
				at = start;
				continue;
			}
		}
		at = next;
		if (good)
		{
			if (!within(at) || (hands && hand_by(before_mask, at)))
				return false;
			colour = sharp_of(before_scene, off_edges(before_depth, at));
			return true;
		}
	}
	return false;
}
// What neither frame shows, behind a thing: what is next to that thing in the newer one, mirrored at its
// outline.
bool from_beside(float2 from, float2 look, float4x4 look_own, out float3 colour)
{
	colour = 0.0;
	const float far_off = lane_at(7, from).z;
	if (far_off > 1e5)
		return false;
	bool seen;
	const float2 at = through(look, inverted > 0.5 ? far_off : 1.0 - far_off, look_own, seen);
	if (!seen || !within(at))
		return false;
	const float hides_it = nearness(depth_at(at)), most = far_off + 0.4 * max(hides_it - far_off, 0.0) + 1e-6;
	if (hides_it < far_off * 1.3 && hand_at(fresh_mask, at) <= 0.0)
	{
		colour = sharp_of(fresh_scene, at);
		return true;
	}
	[loop] for (int i = 0; i < 24; i++)
	{
		const float2 way = float2((i & 1) ? 1.0 : -1.0, 0.0);
		float hides = 12.0 * float(i >> 1), clear_at = hides + 12.0;
		if (!within(at + way * clear_at) || hand_at(fresh_mask, at + way * clear_at) > 0.0 || nearness(depth_at(at + way * clear_at)) > most)
			continue;
		[loop] for (int k = 0; k < 3; k++)
		{
			const float m = 0.5 * (hides + clear_at);
			if (nearness(depth_at(at + way * m)) > most)
				hides = m;
			else
				clear_at = m;
		}
		const float2 there = at + way * (2.0 * clear_at + 2.0);
		colour = sharp_of(fresh_scene, within(there) && nearness(depth_at(there)) <= most ? there : at + way * (clear_at + 2.0));
		return true;
	}
	return false;
}
// Where a thing seen here in the newer frame is in this picture. What stands still: where the cameras have it. What moves by
// itself: as far along its way over the screen.
// (`own_look`: from the newer frame to where it is shown. A made picture is turned on yet before it is.)
float2 comes_to(float2 at, float4x4 own_look)
{
	const float d = depth_at(at);
	bool seen, seen_then;
	const float2 stood = through(at, d, own_look, seen);
	if (told.z < 0.5 || nearness(d) < 1e-7)
		return seen ? stood : at;
	const float2 by = through(at, d, to_before, seen_then) - at, went = motion[uint2(clamp(at * depth_size / size, 0.0, depth_size - 1.0))] * told.xy;
	if (seen && seen_then && length(went - by) < max(1.5, 0.05 * length(by)))
		return stood;
	const float2 on_it = through(at + made_how.x * went, d, to_aimed, seen);
	return seen ? on_it : at;
}
// (a: 0 where neither frame shows it.)
float4 made_anew(float2 own, float2 look, float2 from)
{
	const float ago = made_how.x;
	// The gun: where it is on the way between the two frames, by its own motion. (It is not turned.)
	float held_here = 0.0;
	float3 gun = 0.0;
	if (mask_size.x > 0.5 && lane_at(7, own).w > 0.5)
	{
		float2 its = own - ago * told_gun.xy;
		if (hand_at(fresh_mask, its) > 0.5)
			its = own - ago * moves(its, true);
		const float2 step = size / mask_size, grid = its / step - 0.5, f = frac(grid), corner = (floor(grid) + 0.5) * step;
		const float4 hand = float4(hand_at(fresh_mask, corner) > 0.5, hand_at(fresh_mask, corner + float2(step.x, 0.0)) > 0.5, hand_at(fresh_mask, corner + float2(0.0, step.y)) > 0.5, hand_at(fresh_mask, corner + step) > 0.5);
		held_here = smoothstep(0.25, 0.75, lerp(lerp(hand.x, hand.y, f.x), lerp(hand.z, hand.w, f.x), f.y));
		if (held_here > 0.0)
			gun = sharp_of(fresh_scene, its);
		if (held_here >= 1.0)
			return float4(gun, 1.0);
	}
	// The world: everything as far as can be, first; then each thing by what it moves beyond that.
	bool seen;
	const float4x4 look_own = mul(to_drawn, to_own), own_look = mul(own_made, to_aimed);
	const float2 far_place = through(look, inverted > 0.5 ? 0.0 : 1.0, look_own, seen);
	const float2 far_way = far_then(far_place) - far_place;
	const float4 near_here = lane_at(6, from), near_there = lane_at(6, far_place);
	const bool hands = mask_size.x > 0.5 && max(lane_at(7, from).w, lane_at(7, far_place).w) > 0.5;
	// (First what stands still, from near to far: see `reach`. Nothing can be in front of that but what goes its own way.)
	const int2 all_of = lanes_of(), corner = clamp(int2(floor(look / 16.0 - 0.5)), 0, all_of - 2), mine = clamp(int2(look / 16.0), 0, all_of - 1);
	const float own_first = lanes[FIRST + mine.y * all_of.x + mine.x].x;
	const float first = max(max(lanes[FIRST + corner.y * all_of.x + corner.x].x, lanes[FIRST + corner.y * all_of.x + corner.x + 1].x),
		max(lanes[FIRST + (corner.y + 1) * all_of.x + corner.x].x, lanes[FIRST + (corner.y + 1) * all_of.x + corner.x + 1].x));
	const bool others = max(near_here.w, near_there.w) > 3.0;
	float2 found = far_place;
	float best = -1.0, hider = 0.0;
	[loop] for (int i = -2; i < (others ? 4 : 1); i++)
	{
		if (i <= 0 && best >= 0.0 || i == -1 && own_first > first * 0.95)
			continue;
		float2 at = far_place;
		if (i < 0)
		{
			const float as_near = i == -2 ? first : own_first;
			at = through(look, inverted > 0.5 ? as_near : 1.0 - as_near, look_own, seen);
		}
		else if (i == 1)
			at = from;
		else if (i == 2)
			at = far_place - ago * (near_here.xy - far_way);
		else if (i == 3)
			at = far_place - ago * (near_there.xy - far_way);
		float off = 1e6;
		[loop] for (int k = 0; k < 4 && off > 0.5; k++)
		{
			if (!within(at))
			{
				off = 1e6;
				break;
			}
			if (hands && hand_by(fresh_mask, at))
			{
				off = 1e6;
				hider = 1.0;
				break;
			}
			const float2 next = at + look - comes_to(at, own_look);
			off = length(next - at);
			if (off > 0.5)
				at = next;
		}
		if (off > 1.0)
		{
			if (within(at))
				hider = max(hider, max(nearness(depth_at(at)), first));
			continue;
		}
		const float near = nearness(depth_at(at));
		if (near > best)
		{
			best = near;
			found = at;
		}
	}
	float3 world;
	float2 as_it_was = far_place + far_way;
	if (best < 0.0 && hider > 0.0 && hider < 1.0)
		as_it_was = through(look, inverted > 0.5 ? hider : 1.0 - hider, mul(look_own, to_before), seen);
	if (best >= 0.0)
	{
		const float2 off = off_edges(depth, found);
		// (Beside the thing it was beside, it stays as it is.)
		if (any(off != found) && length(comes_to(found + found - off, own_look) - look - (found - off)) > 1.5)
			found = off;
		world = sharp_of(fresh_scene, found);
	}
	else if (!from_before(far_place, from, look, mul(before_made, to_aimed), as_it_was, hider > 0.0 ? hider : 1.0, hands, world))
	{
		if (hider <= 0.0 && held_here <= 0.0)
			return 0.0;
		if (hider <= 0.0 || hider >= 1.0 || !from_beside(from, look, look_own, world))
			world = plates.x > 0 ? behind(look) : sharp_of(scene, mirrored(from));
	}
	return float4(lerp(world, gun, held_here), 1.0);
}

// What the plate has where the aimed camera looks at this pixel.
float3 behind(float2 own)
{
	float near;
	bool seen;
	float2 uv = in_plate(own, mul(to_drawn, to_plate), 5, near, seen);
	float4 found = plate.SampleLevel(smooth_clamp, clamp(uv, 0.001, 0.999), 0);
	if (any(uv < 0.001) || any(uv > 0.999))
		found = 0.0;
	return found.a > 0.995 ? found.rgb : found.rgb + soft_at(saturate(uv)) * (1.0 - found.a);
}

// A turn shows what was never drawn: a strip along the edge. Filled in from what is next to it, it was a blur with a border,
// on every fast turn. Nothing is filled in: the outer part of the picture is drawn out over the strip, smoothly, the more
// the nearer the edge, and not at all around the middle, where the mouse points. So this is where `own` looks in its place.
float2 pulled(float2 own)
{
	bool seen[4];
	float2 corner[4];
	[unroll] for (int i = 0; i < 4; i++)
		corner[i] = through(float2((i & 1) ? size.x : 0.0, (i & 2) ? size.y : 0.0), inverted > 0.5 ? 0.0 : 1.0, to_aimed, seen[i]);
	if (!(seen[0] && seen[1] && seen[2] && seen[3]))
		return own;
	// (Where the picture's own four sides are shown, on this pixel's row and column.)
	const float2 down = saturate((own.yy - float2(corner[0].y, corner[1].y)) / max(float2(corner[2].y - corner[0].y, corner[3].y - corner[1].y), 1.0));
	const float2 along = saturate((own.xx - float2(corner[0].x, corner[2].x)) / max(float2(corner[1].x - corner[0].x, corner[3].x - corner[2].x), 1.0));
	const float left = lerp(corner[0].x, corner[2].x, down.x), right = lerp(corner[1].x, corner[3].x, down.y);
	const float top = lerp(corner[0].y, corner[1].y, along.x), bottom = lerp(corner[2].y, corner[3].y, along.y);
	const float4 gap = float4(max(float2(left, top), 0.0), max(size - float2(right, bottom), 0.0));
	const float4 room = min(max(gap * 3.0, 1.0), 0.4 * size.xyxy), by = min(gap, room * 0.45);
	const float4 near_by = saturate(1.0 - float4(own, size - own) / room);
	const float4 add = by * near_by * near_by;
	return own + add.xy - add.zw;
}

// World icons (quest markers, names, loot labels). The game draws them into the same layer as the minimap, where their
// things stand in the frame as drawn; when the world is warped under them they slip off. Which parts of the HUD those
// are is seen from one frame to the next: when the camera turns, they move as the world does and the rest stays.
[numthreads(8, 8, 1)]
void shrink(uint3 id : SV_DispatchThreadID)
{
	float2 at = float2(id.xy) * 4.0 + 1.0;
	float sum = 0.0;
	for (int i = 0; i < 4; i++)
		sum += layer.SampleLevel(smooth_clamp, (at + float2(i & 1, i >> 1) * 2.0) / size, 0).a;
	cover_now[id.xy] = sum * 0.25;
}
float prev_at(int2 q, int2 last)
{
	return all(q >= 0) && all(q <= last) ? cover_prev[q] : 0.0;
}
// Under the cover, in the same picture, two more of its size, by the place on the screen and not by the tile, so that a
// label passing over a line of fixed text does not take it along, nor is torn by it: what is remembered to stay at this
// place (how surely, in 64ths, and behind the point the cover it has), and whether that is what is there now (0 to 1).
int2 memory_at(int2 q)
{
	return int2(q.x, q.y + int(size.y) / 4 + 1);
}
int2 fixed_at(int2 q)
{
	return int2(q.x, q.y + 2 * (int(size.y) / 4 + 1));
}
[numthreads(8, 8, 1)]
void settle(uint3 id : SV_DispatchThreadID)
{
	int2 last = int2(size) / 4 - 1, q = int2(id.xy);
	if (any(q > last))
		return;
	float kept = cover_prev[memory_at(q)], known = floor(kept) / 64.0, its = frac(kept) / 0.9, cover = cover_now[q];
	const float was_here = its;
	// (The HUD sways by a little: what it has next to this place will do.)
	float off = abs(cover - its);
	bool moving = false; // (seen to go with the world just now)
	for (int n = 0; n < 4; n++)
	{
		float other = cover_prev[memory_at(clamp(q + int2(n < 2 ? n * 2 - 1 : 0, n < 2 ? 0 : n * 2 - 5), 0, last))];
		if (other >= 16.0)
			off = min(off, abs(cover - frac(other) / 0.9));
	}
	// (With something else behind or over it there is more cover than its own, never less.)
	bool same = off < 0.12 || (its > 0.12 && cover > its);
	bool seen;
	float2 middle = (float2(q) + 0.5) * 4.0;
	float2 was = through(middle, inverted > 0.5 ? 0.0 : 1.0, to_prev, seen);
	int2 shift = int2(round((was - middle) * 0.25));
	// The HUD's own figures and bars change where they stand (a speedometer, ammunition). What is new here belongs to what
	// stays if that is all around it, and nothing loose was at the place it would have come from with the world.
	bool came = false;
	// (And what is even, a bar's inside or a straight border, tells nothing by itself: it is as it was at this place while
	// the view turned, and so is what is known to stay around it.)
	const bool still = known < 0.5 && cover > 0.02 && abs(cover - cover_prev[q]) < 0.05 && dot(shift, shift) >= 9;
	if (fresh > 0.5 && seen && (still || (off >= 0.05 && (cover > 0.02 || known >= 0.5))))
	{
		int j;
		if (cover > its && !still)
			[loop] for (j = 0; j < 9; j++)
			{
				int2 from = q + shift + int2(j % 3, j / 3) - 1;
				if (any(from < 0) || any(from > last))
				{
					came = true;
					continue;
				}
				float there = cover_prev[from], note_there = cover_prev[memory_at(from)];
				if (there > 0.02 && there > 0.3 * cover && !(note_there >= 31.5 && abs(there - frac(note_there) / 0.9) < 0.12))
					came = true;
			}
		int2 was_tile = int2(floor(was / 32.0));
		const bool going = kind_prev[q / 8] > 0.1 || (all(was >= 0.0) && all(was < size) && kind_prev[was_tile] > 0.1);
		// (Row upon row of the same bars: one seems to come from another's place. Much that is unchanged all around settles it;
		// under a label there is little of that.)
		if (!going)
		{
			int around = 0;
			[loop] for (j = 0; j < 49; j++)
			{
				int2 by = clamp(q + (int2(j % 7, j / 7) - 3) * 3, 0, last);
				float one = cover_prev[memory_at(by)], ink = frac(one) / 0.9;
				around += one >= 31.5 && ink > 0.06 && abs(cover_now[by] - ink) < 0.12 ? 1 : 0;
			}
			if (around >= (came ? 12 : still ? 8 : 4))
			{
				known = max(known, 0.5);
				cover_now[memory_at(q)] = floor(known * 64.0 + 0.5) + saturate(cover) * 0.9;
				cover_now[fixed_at(q)] = known + 2.0;
				return;
			}
		}
	}
	if (fresh > 0.5 && seen && dot(shift, shift) >= 9)
	{
		static const int2 ways[5] = {int2(0, 0), int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1)};
		float now[25], content = 0.0;
		int k, i;
		for (i = 0; i < 25; i++)
		{
			int2 at = q + int2(i % 5, i / 5) - 2;
			now[i] = any(at < 0) || any(at > last) ? 0.0 : cover_now[at];
			content += now[i];
		}
		if (content > 0.5)
		{
			float s = 100.0, g = 100.0;
			[loop] for (k = 0; k < 5; k++)
			{
				float stays = 0.0, goes = 0.0;
				[loop] for (i = 0; i < 25; i++)
				{
					int2 at = q + int2(i % 5, i / 5) - 2 + ways[k];
					stays += abs(now[i] - prev_at(at, last));
					goes += abs(now[i] - prev_at(at + shift, last));
				}
				s = min(s, stays);
				g = min(g, goes);
			}
			float told = (g - s) / (s + g + 0.5);
			if (told > 0.2)
			{
				// (Three frames of it in a row, or so: a label that walks along with the view for one is not the HUD's own.)
				// (A label that lies over it is not taken for its own ink: with that gone again it would seem to have lost some.)
				its = known < 0.3 ? cover : abs(cover - its) < 0.12 ? lerp(its, cover, 0.3) : same ? lerp(its, cover, 0.05) : its;
				known += same || known < 0.3 ? told * 0.22 : 0.0;
				same = same || known < 0.23;
			}
			else if (told < 0.0)
				known += told * (same ? 0.15 : 0.03);
			moving = told < -0.12 && cover > 0.02;
		}
	}
	// (Its own ink is gone: with something over it there can only be more. So it is not there any more, whether the camera
	// turns or not; remembered on, it would be drawn where the game has nothing.)
	const bool gone = !same && was_here > 0.06 && cover < was_here - 0.1;
	if (gone)
		known -= 0.2;
	known = saturate(known);
	cover_now[memory_at(q)] = floor(known * 64.0 + 0.5) + saturate(its) * 0.9;
	// (2 more: it is here just as it was, with nothing else. Below 0: it is known to stay here, but there is something else over it now, which may go with the world.)
	// (What is not known to stay: 0.25 where it is seen to move, 0 where nothing tells. Below -2: known to stay, and what is over it moves.)
	const float sure = known >= 0.5 ? known : moving ? 0.25 : 0.0;
	cover_now[fixed_at(q)] = cover <= 0.02 || gone ? 0.0 : same && off < 0.12 ? (known >= 0.5 && abs(cover - was_here) < 0.05 ? known + 2.0 : sure) :
		known >= 0.5 ? -known - (moving ? 2.0 : 0.0) : sure;
}
// What stays, kept as it looks while nothing is over it: where a label passes over it, the label goes on its way whole,
// and this is laid on in its place. (Before, the label left pieces of itself there.)
[numthreads(8, 8, 1)]
void note(uint3 id : SV_DispatchThreadID)
{
	if (any(id.xy >= uint2(size)) || cover_now[fixed_at(int2(min(id.xy / 4, uint2(size) / 4 - 1)))] < 2.5)
		return;
	float a = saturate(layer[id.xy].a);
	uint4 v = uint4(float4(saturate(shown[id.xy].rgb - scene[id.xy].rgb * (1.0 - a)), a) * 255.0 + 0.5);
	fixed_look[id.xy] = v.r | v.g << 8 | v.b << 16 | v.a << 24;
}
// Colour without cover: the glow around the HUD's figures, a haze over it all. It tells nothing of itself, and went with the
// world as all that is not known does: red and blue clouds in the street, off to the side of every line of text. It goes
// where the ink nearest to it goes; and stays, if there is none. (1.5: nothing here by itself, and it stays.)
static const float STAYS_BARE = 1.5;
[numthreads(8, 8, 1)]
void halo(uint3 id : SV_DispatchThreadID)
{
	int2 last = int2(size) / 4 - 1, q = int2(id.xy);
	if (any(q > last) || cover_now[q] > 0.02)
		return;
	const float2 uv = (float2(q) + 0.5) * 4.0 / size;
	const float3 more = abs(shown.SampleLevel(smooth_clamp, uv, 0).rgb - scene.SampleLevel(smooth_clamp, uv, 0).rgb);
	if (max(more.r, max(more.g, more.b)) > 0.012)
	{
		static const int2 ways[8] = {int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1), int2(1, 1), int2(-1, -1), int2(1, -1), int2(-1, 1)};
		static const int far_off[8] = {1, 2, 3, 4, 6, 8, 10, 12};
		[loop] for (int i = 0; i < 64; i++)
		{
			const int2 at = q + ways[i & 7] * far_off[i >> 3];
			if (any(at < 0) || any(at > last) || cover_now[at] <= 0.02)
				continue;
			const float its = cover_now[fixed_at(at)];
			if (its <= -2.0 || (its > 0.2 && its < 0.5) || (its < 0.5 && kind_now[at / 8] > (its <= -0.5 ? 0.1 : -0.1)))
				return;
			break;
		}
	}
	cover_now[fixed_at(q)] = STAYS_BARE;
}
[numthreads(8, 8, 1)]
void judge(uint3 id : SV_DispatchThreadID)
{
	int2 last = int2(size) / 4 - 1;
	float2 middle = (float2(id.xy) + 0.5) * 32.0;
	bool seen;
	float2 was = through(middle, inverted > 0.5 ? 0.0 : 1.0, to_prev, seen);
	int2 shift = int2(round((was - middle) * 0.25));
	// What was known: of what stays, at this place; of what goes with the world, at the place it was then.
	float known = min(kind_prev[id.xy], 0.0);
	int2 tile = int2(floor(was / 32.0));
	if (seen && all(was >= 0.0) && all(was < size))
		known += max(kind_prev[tile], 0.0);
	float told = 0.0;
	if (seen && fresh > 0.5 && dot(shift, shift) >= 9)
	{
		float stays[9], goes[9], content = 0.0;
		int k;
		for (k = 0; k < 9; k++)
			stays[k] = goes[k] = 0.0;
		int2 first = int2(id.xy) * 8 - 8;
		for (int y = 0; y < 12; y++)
			for (int x = 0; x < 12; x++)
			{
				int2 q = first + int2(x, y) * 2;
				if (any(q < 0) || any(q > last))
					continue;
				// (What is known to stay by itself says nothing of the rest of its tile.)
				float free = 1.0 - smoothstep(0.3, 0.6, cover_now[fixed_at(q)]);
				if (free <= 0.0)
					continue;
				float now = cover_now[q];
				content += now * free;
				[unroll] for (k = 0; k < 9; k++)
				{
					int2 near_by = int2(k % 3, k / 3) - 1;
					stays[k] += free * abs(now - prev_at(q + near_by, last));
					goes[k] += free * abs(now - prev_at(q + shift + near_by, last));
				}
			}
		float s = stays[0], g = goes[0];
		for (k = 1; k < 9; k++)
		{
			s = min(s, stays[k]);
			g = min(g, goes[k]);
		}
		if (content > 0.5)
			told = (s - g) / (s + g + 1.0);
	}
	// (Plainly on its way: what stayed here before was something else.)
	if (told > 0.25)
		known = max(known, 0.0);
	// (Nothing to tell it by while the camera stands: what is known stays known, for as long as there is HUD here.)
	float left = 0.0;
	for (int v = 0; v < 8; v += 2)
		for (int u = 0; u < 8; u += 2)
		{
			int2 q = min(int2(id.xy) * 8 + int2(u, v), last);
			left += cover_now[q] * (1.0 - smoothstep(0.3, 0.6, cover_now[fixed_at(q)]));
		}
	float keep_it = told != 0.0 ? 0.85 : left > 0.2 ? 1.0 : 0.6;
	kind_now[id.xy] = clamp(known * keep_it + told * 0.6, -1.0, 1.0);
}
// One thing is made of many tiles (a line of speech, its box), and a tile of even colour tells nothing by itself: what
// the tiles around it know is taken in, the surer the more. Run from kind_now to spread_to and back, a few times.
[numthreads(8, 8, 1)]
void spread(uint3 id : SV_DispatchThreadID)
{
	int2 tiles = int2(size) / 32, p = int2(id.xy);
	if (any(p > tiles))
		return;
	float mine = kind_now[p], sum = mine * abs(mine) * 2.0, weight = abs(mine) * 2.0 + 0.02;
	for (int y = -1; y <= 1; y++)
		for (int x = -2; x <= 2; x++)
		{
			int2 q = p + int2(x, y);
			if (any(q < 0) || any(q > tiles))
				continue;
			float one = kind_now[q];
			sum += one * abs(one);
			weight += abs(one);
		}
	spread_to[p] = sum / weight;
}
// (What is not known yet goes with the world: the HUD's fixed parts are there all the time and soon known, what stands in
// the world comes into view anew with every turn, and would stay behind until it was told.)
static const float GOES = -0.1;
bool with_world(float2 at)
{
	if (icons < 0.5 || any(at < 0.0) || any(at >= size))
		return false;
	float stays = cover_now[fixed_at(int2(min(at, size - 4.0)) / 4)];
	if (stays >= 0.5)
		return false;
	if (stays <= -2.0 || stays > 0.2)
		return true;
	return kind_now[uint2(at) / 32] > (stays <= -0.5 ? 0.1 : GOES);
}

bool ink_stays(float2 at)
{
	const float its = cover_now[fixed_at(int2(clamp(at, 0.0, size - 4.0)) / 4)];
	return its >= 0.5 && its != STAYS_BARE;
}

// Whether the HUD has something at this pixel that is to be taken along to another place: not where what stays has its own
// ink, under or over the label (it was taken along in scraps).
bool to_take(float2 at)
{
	if (!with_world(at))
		return false;
	// (Read smoothly, half a pixel of what stays next to it would come along, as a hairline.)
	[unroll] for (int k = 0; k < 4; k++)
		if (ink_stays(at + float2((k & 1) ? 0.5 : -0.5, (k & 2) ? 0.5 : -0.5)))
			return false;
	if (cover_now[fixed_at(int2(min(at, size - 4.0)) / 4)] > -0.5)
		return true;
	int2 p = int2(at), last = int2(size) - 1;
	return (fixed_look[p] >> 24) < 20 && (fixed_look[min(p + int2(1, 0), last)] >> 24) < 20 && (fixed_look[max(p - int2(1, 0), 0)] >> 24) < 20 &&
		(fixed_look[min(p + int2(0, 1), last)] >> 24) < 20 && (fixed_look[max(p - int2(0, 1), 0)] >> 24) < 20;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	if (id.x >= uint(size.x) || id.y >= uint(size.y))
		return;
	float2 own = float2(id.xy) + 0.5;
	float3 under = scene[id.xy].rgb;
	float3 here = hud > 0.5 ? shown[id.xy].rgb : under;
	result[id.xy] = float4(here, 1.0);
	const bool stays = stays_put(own);
	if (stays && ((icons < 0.5 && made.x != 1) || exact > 0.5))
		return;

	// The first guess: as if what is here were as far away as can be. For a turn alone this is already the place.
	bool seen;
	const float2 look = exact > 0.5 ? own : pulled(own);
	float2 from = through(look, inverted > 0.5 ? 0.0 : 1.0, to_drawn, seen);
	if (!seen)
		return;
	// (Where the HUD has what stands in the world here.)
	bool seen_hud;
	const float2 turned = through(from, inverted > 0.5 ? 0.0 : 1.0, to_hud, seen_hud);
	// Did the camera move, or only turn? For a turn alone the depth does not matter, and this is the place already.
	bool seen_near;
	float2 near_guess = through(look, inverted > 0.5 ? 0.02 : 0.98, to_drawn, seen_near);
	float shift = seen_near ? length(near_guess - from) : size.x;
	float anew = 0.0;
	if (made.x > 0)
	{
		told = lanes[TOLD];
		told_gun = lanes[TOLD + 1];
		if (made.x == 1)
			anew = max(doubted(own), doubted(from));
	}
	if (stays)
		from = own;
	else if (shift > 0.05)
	{
		const float2 turned_to = from;
		if (anew < 1.0)
			from = search(look, from, shift);
		if (made.x == 1 && anew < 1.0)
			anew = max(anew, doubted(from));
		if (anew >= 1.0)
			from = turned_to;
	}
	float4 new_one = 0.0;
	if (anew > 0.0)
	{
		new_one = made_anew(own, look, through(look, inverted > 0.5 ? 0.0 : 1.0, to_drawn, seen));
		// (Nothing to make it from: frame generation's after all.)
		if (new_one.a < 0.5)
		{
			if (!stays && anew >= 1.0 && shift > 0.05)
				from = search(look, from, shift);
			anew = 0.0;
		}
	}

	if (exact > 0.5)
	{
		// (The picture holds numbers, not colours: one pixel as it is, or none of it.)
		if (all(from >= 0.0) && all(from < size))
			result[id.xy] = float4(scene[uint2(from)].rgb, 1.0);
		return;
	}
	if (anew <= 0.0 && all(abs(from - own) < 0.01) && all(abs(turned - own) < 0.01))
		return;
	// (Not in this frame: past its edge, or behind what is held in place, the gun.)
	const float past_edge = max(max(-from.x, from.x - size.x), max(-from.y, from.y - size.y));
	float3 warped = under;
	if (!stays && anew < 1.0)
	{
		const bool gun = held(from);
		const float outer = plates.x > 0 ? smoothstep(0.0, 14.0, past_edge) : 0.0;
		float3 earlier;
		if (gun && made.x == 2 && from_before(from, from, from, before_made, far_then(from), 1.0, true, earlier))
			warped = earlier;
		else if (plates.x > 0 && (gun || outer >= 1.0))
			warped = behind(look);
		else
		{
			// (No plate: mirrored at the edge.)
			warped = sharp(mirrored(from));
			float aside = outer;
			if (plates.w > 0)
			{
				// (Where the gun hid the world in this frame or in the one before, frame generation had nothing to make it
				// from and leaves blocks of other places: it is taken from what earlier frames had there.)
				float near_by;
				bool there;
				float2 uv = in_plate(look, mul(to_drawn, to_plate), 3, near_by, there);
				if (there && all(uv > 0.001) && all(uv < 0.999))
				{
					float2 whole;
					plate_near.GetDimensions(whole.x, whole.y);
					const float2 wide = 3.0 / whole;
					float hid = plate_near.SampleLevel(smooth_clamp, uv, 0).y * 2.0;
					[unroll] for (int i = 0; i < 4; i++)
						hid += plate_near.SampleLevel(smooth_clamp, uv + wide * float2((i & 1) ? 1.0 : -1.0, (i & 2) ? 1.0 : -1.0), 0).y;
					aside = max(aside, smoothstep(0.1, 1.0, hid) * smoothstep(0.9, 1.0, plate.SampleLevel(smooth_clamp, uv, 0).a));
				}
			}
			if (aside > 0.0)
				warped = lerp(warped, behind(look), aside);
		}
	}
	if (anew > 0.0)
		warped = lerp(warped, new_one.rgb, anew);
	float3 o = warped;
	if (hud > 0.5)
	{
		// (First what goes with the world, from where the turn alone takes it; then what stays, over it.)
		float2 its_place = turned;
		bool goes = seen_hud && to_take(turned);
		if (seen_hud && !goes && icons > 0.5 && all(turned >= 0.0) && all(turned < size) && kind_now[uint2(turned) / 32] > GOES &&
			cover_now[fixed_at(int2(min(turned, size - 4.0)) / 4)] != STAYS_BARE)
		{
			// (Something that stays was drawn over it there: what is next to that.)
			static const float2 ways[4] = {float2(0, -1), float2(0, 1), float2(-1, 0), float2(1, 0)};
			[loop] for (int i = 0; i < 28 && !goes; i++)
			{
				its_place = turned + ways[i & 3] * 4.0 * float((i >> 2) + 1);
				// (Nothing there: nothing is under this either. Looked for further on, scraps of what stays were found.)
				if (cover_now[fixed_at(int2(clamp(its_place, 0.0, size - 4.0)) / 4)] == STAYS_BARE)
					break;
				goes = to_take(its_place);
			}
		}
		if (goes)
		{
			float2 uv = its_place / size;
			float through_it = 1.0 - saturate(layer.SampleLevel(smooth_clamp, uv, 0).a);
			float3 its = shown.SampleLevel(smooth_clamp, uv, 0).rgb - scene.SampleLevel(smooth_clamp, uv, 0).rgb * through_it;
			o = o * through_it + its;
		}
		if (!with_world(own))
		{
			float through_it = 1.0 - saturate(layer[id.xy].a);
			o = here + (o - under) * through_it;
		}
		else if (cover_now[fixed_at(int2(min(own, size - 4.0)) / 4)] <= -0.5)
		{
			uint v = fixed_look[id.xy];
			o = o * (1.0 - float(v >> 24) / 255.0) + float3(v & 255, v >> 8 & 255, v >> 16 & 255) / 255.0;
		}
	}
	result[id.xy] = float4(max(o, 0.0), 1.0);
}
)HLSL";

constexpr uint32_t VIEWS = 24, SRVS = 13, SETS = 64, PLATES = 3, BETWEEN = 768, WORK = 49152, TOLD = 8 * WORK, LANES = TOLD + 16 + WORK;

struct Pass
{
	ComPtr<ID3D12RootSignature> signature;
	ComPtr<ID3D12PipelineState> pipeline, shrink, judge, renew, spread, settle, note, gather, fill, halo, check, lane, reach;
	ComPtr<ID3D12DescriptorHeap> heap;
	ComPtr<ID3D12Resource> cameras; // (For a caller that gives no buffer of its own.)
	uint8_t *map = nullptr;
	uint32_t step = 0, next = 0;
	// For the world icons: the HUD's cover and what each tile of it is, of this frame and of the last warped one.
	// (Three in turn: the add-on's extra frames still read a frame's own while the next are told.)
	ComPtr<ID3D12Resource> cover[3], kind[3], aside, look;
	std::vector<ComPtr<ID3D12Resource>> old; // (A size no longer used: the card may still read it. It seldom changes.)
	uint32_t width = 0, height = 0, turn = 0; // (turn: the one told last)
	// The plates (see `renew`), three in turn, and the camera each was made for.
	ComPtr<ID3D12Resource> soft, lanes, told;
	const float *told_map = nullptr;
	struct Plate
	{
		ComPtr<ID3D12Resource> colour, near_by;
		float drawn[32];
		double pos[3];
		bool placed;
		uint64_t at_ms; // 0: none
	} plates[PLATES] = {};
	uint32_t plate = 0, plates_like[3] = {};
	float drawn[32] = {}; // the last warped frame's cameras
	uint64_t at_ms = 0;   // and when that was
	bool always_fresh = false; // (the test draws its frames slowly)
};
// (Never let go of: the card may be at it when the game ends.)
Pass &pass()
{
	static Pass *const one = new Pass;
	return *one;
}

uint32_t plate_cells(uint32_t size) { return (std::max)(1u, size * 11 / 20 / 16); } // (the plate's, of 16 each: half of SPREAD)
bool plate_objects(ID3D12Device *device, uint32_t width, uint32_t height, DXGI_FORMAT colour)
{
	Pass &p = pass();
	const DXGI_FORMAT format = colour == DXGI_FORMAT_R16G16B16A16_FLOAT ? colour : DXGI_FORMAT_R10G10B10A2_UNORM;
	const uint32_t like[3] = {width, height, static_cast<uint32_t>(format)};
	if (memcmp(like, p.plates_like, sizeof(like)) == 0)
		return p.soft != nullptr;
	memcpy(p.plates_like, like, sizeof(like));
	// (Half the picture's fineness, wider by SPREAD; whole cells of 16; no more cells than WORK.)
	const uint32_t across = plate_cells(width) * 16, down = plate_cells(height) * 16;
	if (p.soft != nullptr)
		p.old.push_back(std::move(p.soft));
	p.soft.Reset();
	D3D12_HEAP_PROPERTIES heap = {};
	heap.Type = D3D12_HEAP_TYPE_DEFAULT;
	for (Pass::Plate &one : p.plates)
	{
		one.at_ms = 0;
		for (ComPtr<ID3D12Resource> *it : {std::addressof(one.colour), std::addressof(one.near_by)})
		{
			if (*it != nullptr)
				p.old.push_back(std::move(*it));
			it->Reset();
			D3D12_RESOURCE_DESC desc = {};
			desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
			desc.Width = across;
			desc.Height = down;
			desc.DepthOrArraySize = desc.MipLevels = 1;
			desc.Format = it == std::addressof(one.colour) ? format : DXGI_FORMAT_R16G16_FLOAT;
			desc.SampleDesc.Count = 1;
			desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
			if (across / 16 * (down / 16) > WORK || FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, nullptr, IID_PPV_ARGS(it->GetAddressOf()))))
				return false;
		}
	}
	D3D12_RESOURCE_DESC desc = {};
	desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
	desc.Width = 16ull * WORK * 5;
	desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
	desc.SampleDesc.Count = 1;
	desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
	desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
	return SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&p.soft)));
}

bool icon_objects(ID3D12Device *device, uint32_t width, uint32_t height)
{
	Pass &p = pass();
	if (p.width == width && p.height == height)
		return p.cover[0] != nullptr;
	for (ComPtr<ID3D12Resource> *one : {std::addressof(p.cover[0]), std::addressof(p.cover[1]), std::addressof(p.cover[2]), std::addressof(p.kind[0]), std::addressof(p.kind[1]), std::addressof(p.kind[2]), std::addressof(p.aside), std::addressof(p.look)})
		if (*one != nullptr)
			p.old.push_back(std::move(*one));
	p.width = width;
	p.height = height;
	p.at_ms = 0;
	ComPtr<ID3D12Resource> made[8];
	for (int i = 0; i < 8; i++)
	{
		D3D12_HEAP_PROPERTIES heap = {};
		heap.Type = D3D12_HEAP_TYPE_DEFAULT;
		D3D12_RESOURCE_DESC desc = {};
		desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
		desc.Width = i == 7 ? width : i < 3 ? width / 4 + 1 : width / 32 + 1;
		desc.Height = i == 7 ? height : i < 3 ? (height / 4 + 1) * 3 : height / 32 + 1;
		desc.DepthOrArraySize = desc.MipLevels = 1;
		desc.Format = i == 7 ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R32_FLOAT; // (the one format every card reads back from a UAV)
		desc.SampleDesc.Count = 1;
		desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
		if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr, IID_PPV_ARGS(&made[i]))))
			return false;
	}
	for (int i = 0; i < 3; i++)
	{
		p.cover[i] = made[i];
		p.kind[i] = made[3 + i];
	}
	p.aside = made[6];
	p.look = made[7];
	return true;
}
} // namespace

bool Latewarp::check(uint32_t result, const char *what)
{
	lastResult_ = result;
	if (SUCCEEDED(static_cast<HRESULT>(result)))
		return true;
	char text[160];
	snprintf(text, sizeof(text), "%s failed: 0x%08X", what, result);
	status_ = text;
	logf("Frame Warp: open warp: %s", text);
	return false;
}

bool Latewarp::init(ID3D12Device *device, const std::wstring &, const std::wstring &)
{
	if (tried_)
		return supported_;
	tried_ = true;
	device_ = device;
	Pass &p = pass();
	ComPtr<ID3DBlob> codes[13], errors, blob;
	const char *const entries[13] = {"main", "shrink", "judge", "renew", "spread", "settle", "note", "gather", "fill", "halo", "check", "lane", "reach"};
	for (int i = 0; i < 13; i++)
	{
		const HRESULT compiled = D3DCompile(SOURCE, sizeof(SOURCE) - 1, "openwarp", nullptr, nullptr, entries[i], "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &codes[i], &errors);
		if (FAILED(compiled))
		{
			logf("Frame Warp: open warp: the shader did not compile: %.900s", errors != nullptr ? static_cast<const char *>(errors->GetBufferPointer()) : "?");
			return check(compiled, "compile the shader");
		}
	}
	D3D12_DESCRIPTOR_RANGE ranges[2] = {};
	ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
	ranges[0].NumDescriptors = SRVS;
	ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
	ranges[1].NumDescriptors = VIEWS - SRVS;
	ranges[1].OffsetInDescriptorsFromTableStart = SRVS;
	D3D12_ROOT_PARAMETER parameters[4] = {};
	parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
	parameters[0].DescriptorTable.NumDescriptorRanges = 2;
	parameters[0].DescriptorTable.pDescriptorRanges = ranges;
	// (Read when the card gets to the warp, not when it is recorded: the newest aim is written as late as that.)
	parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
	parameters[1].Descriptor.ShaderRegister = 0;
	parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
	parameters[2].Constants.ShaderRegister = 1;
	parameters[2].Constants.Num32BitValues = 12;
	parameters[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
	parameters[3].Descriptor.ShaderRegister = 2;
	D3D12_STATIC_SAMPLER_DESC sampler = {};
	sampler.Filter = D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
	sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
	sampler.MaxLOD = D3D12_FLOAT32_MAX;
	D3D12_ROOT_SIGNATURE_DESC desc = {};
	desc.NumParameters = 4;
	desc.pParameters = parameters;
	desc.NumStaticSamplers = 1;
	desc.pStaticSamplers = &sampler;
	if (!check(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors), "serialize the root signature") ||
		!check(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&p.signature)), "root signature"))
		return false;
	D3D12_COMPUTE_PIPELINE_STATE_DESC state = {};
	state.pRootSignature = p.signature.Get();
	ComPtr<ID3D12PipelineState> *const pipelines[13] = {std::addressof(p.pipeline), std::addressof(p.shrink), std::addressof(p.judge), std::addressof(p.renew), std::addressof(p.spread), std::addressof(p.settle), std::addressof(p.note), std::addressof(p.gather), std::addressof(p.fill), std::addressof(p.halo), std::addressof(p.check), std::addressof(p.lane), std::addressof(p.reach)};
	for (int i = 0; i < 13; i++)
	{
		state.CS = {codes[i]->GetBufferPointer(), codes[i]->GetBufferSize()};
		if (!check(device->CreateComputePipelineState(&state, IID_PPV_ARGS(pipelines[i]->GetAddressOf())), "pipeline"))
			return false;
	}
	D3D12_DESCRIPTOR_HEAP_DESC views = {};
	views.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
	views.NumDescriptors = VIEWS * SETS;
	views.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
	if (!check(device->CreateDescriptorHeap(&views, IID_PPV_ARGS(&p.heap)), "descriptor heap"))
		return false;
	p.step = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
	D3D12_HEAP_PROPERTIES upload = {};
	upload.Type = D3D12_HEAP_TYPE_UPLOAD;
	D3D12_RESOURCE_DESC buffer = {};
	buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
	buffer.Width = (256ull + BETWEEN) * SETS;
	buffer.Height = buffer.DepthOrArraySize = buffer.MipLevels = 1;
	buffer.SampleDesc.Count = 1;
	buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
	if (!check(device->CreateCommittedResource(&upload, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&p.cameras)), "camera buffer") ||
		!check(p.cameras->Map(0, nullptr, reinterpret_cast<void **>(&p.map)), "map the camera buffer"))
		return false;
	{
		D3D12_RESOURCE_DESC cells = buffer;
		cells.Width = 16ull * LANES;
		cells.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
		D3D12_HEAP_PROPERTIES kind = {};
		kind.Type = D3D12_HEAP_TYPE_DEFAULT;
		if (!check(device->CreateCommittedResource(&kind, D3D12_HEAP_FLAG_NONE, &cells, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&p.lanes)), "the cells"))
			return false;
		cells.Width = 256;
		cells.Flags = D3D12_RESOURCE_FLAG_NONE;
		kind.Type = D3D12_HEAP_TYPE_READBACK;
		void *map = nullptr;
		if (SUCCEEDED(device->CreateCommittedResource(&kind, D3D12_HEAP_FLAG_NONE, &cells, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&p.told))) && SUCCEEDED(p.told->Map(0, nullptr, &map)))
			p.told_map = static_cast<const float *>(map);
	}
	supported_ = true;
	status_ = "ready";
	logf("Frame Warp: the open warp is ready (a D3D12 compute pass of this build's own; NVIDIA's runtime is not used)");
	return true;
}

bool Latewarp::motionTold(float out[12]) const
{
	const float *const map = pass().told_map;
	if (map == nullptr)
		return false;
	memcpy(out, map, 48);
	return out[11] != 0;
}

void Latewarp::newHistoryForTest()
{
	pass().at_ms = 0;
	pass().width = 0;
	pass().plates_like[0] = 0;
}

void Latewarp::sameMomentForTest()
{
	pass().always_fresh = true;
}

void Latewarp::releaseFeature()
{
	// (Nothing here depends on the picture's size.)
	width_ = height_ = 0;
}

void Latewarp::buildMatrixBuffer(float out[32], const float *targetWorldToView, const float *targetViewToClip, const float *renderedWorldToView,
	const float *renderedViewToClip)
{
	using namespace DirectX;
	// Row-vector maths: clip_target * inverse(VP_target) = world; world * VP_rendered = clip in the rendered frame.
	const XMMATRIX target = XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4 *>(targetWorldToView)) * XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4 *>(targetViewToClip));
	const XMMATRIX rendered = XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4 *>(renderedWorldToView)) * XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4 *>(renderedViewToClip));
	const XMMATRIX m = XMMatrixInverse(nullptr, target) * rendered;
	XMStoreFloat4x4(reinterpret_cast<XMFLOAT4X4 *>(out), m);
	XMStoreFloat4x4(reinterpret_cast<XMFLOAT4X4 *>(out + 16), XMMatrixInverse(nullptr, m));
}

bool Latewarp::evaluate(ID3D12GraphicsCommandList *list, const WarpInputs &in)
{
	if (!supported_)
		return false;
	if (!in.colour || !in.depth || !in.output || in.width == 0 || in.height == 0 ||
		(!in.matrixBuffer && (!in.renderedWorldToView || !in.renderedViewToClip || !in.targetWorldToView || !in.targetViewToClip)))
	{
		status_ = "missing inputs";
		return false;
	}
	Pass &p = pass();
	const bool hud = in.backbuffer != nullptr && in.uiColorAlpha != nullptr, again = in.againPlate >= 0 || in.againHud >= 0;
	const bool drawn_known = in.renderedWorldToView != nullptr && in.renderedViewToClip != nullptr;
	const bool plated = in.earlierFrames && hud && !in.exact && drawn_known && plate_objects(device_, in.width, in.height, in.colour->GetDesc().Format);
	const bool icons = in.worldIcons && !in.keepOnly && hud && !in.exact && drawn_known && icon_objects(device_, in.width, in.height);
	const bool told_before = icons && ((in.sameHud && p.at_ms != 0) || again);
	const uint32_t now = in.againHud >= 0 ? static_cast<uint32_t>(in.againHud) % 3 : told_before ? p.turn : (p.turn + 1) % 3;
	const uint64_t ms = GetTickCount64();
	float drawn[32] = {}, both[32];
	if (drawn_known)
	{
		memcpy(drawn, in.renderedWorldToView, 64);
		memcpy(drawn + 16, in.renderedViewToClip, 64);
	}
	// The plate there is, if it is of the same place and lens, and from this frame's camera to its own.
	const auto to_plate = [&](uint32_t which, float out[32]) {
		const Pass::Plate &one = p.plates[which];
		if (one.at_ms == 0 || (!p.always_fresh && ms - one.at_ms > 1500) || std::fabs(one.drawn[16 + 5] - drawn[16 + 5]) > 0.1f * std::fabs(drawn[16 + 5]))
			return false;
		double step[3] = {}, far_off = 0;
		if (one.placed && in.place != nullptr)
			for (int k = 0; k < 3; k++)
			{
				step[k] = in.place[k] - one.pos[k];
				far_off += step[k] * step[k];
			}
		if (far_off > 3.0 * 3.0)
			return false;
		float moved[16];
		memcpy(moved, drawn, 64);
		for (int k = 0; k < 3; k++)
			moved[12 + k] = static_cast<float>(drawn[12 + k] - (step[0] * drawn[k] + step[1] * drawn[4 + k] + step[2] * drawn[8 + k]));
		buildMatrixBuffer(out, moved, drawn + 16, one.drawn, one.drawn + 16);
		return true;
	};
	// (What a made picture is made anew from: see "Made anew".)
	const WarpInputs::Fresh &own_frame = in.fresh;
	const bool mended = own_frame.colour != nullptr && own_frame.worldToView != nullptr && own_frame.beforeWorldToView != nullptr && !in.exact && drawn_known && !again &&
		(in.width + 15) / 16 * ((in.height + 15) / 16) <= WORK;
	uint32_t at_plate = in.againPlate >= 0 ? static_cast<uint32_t>(in.againPlate) % PLATES : p.plate;
	const bool renewing = plated && in.keepView && !again;
	bool fresh = false;
	// One set of views and numbers for the card. (A plate is read in one and written in another.)
	struct Set
	{
		uint32_t number;
		float *between;
	};
	const auto describe = [&](const Pass::Plate *read, const Pass::Plate *write) {
		const uint32_t set = p.next++ % SETS;
		D3D12_CPU_DESCRIPTOR_HANDLE at = p.heap->GetCPUDescriptorHandleForHeapStart();
		at.ptr += static_cast<size_t>(set) * VIEWS * p.step;
		D3D12_SHADER_RESOURCE_VIEW_DESC none = {};
		none.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		none.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
		none.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		none.Texture2D.MipLevels = 1;
		for (ID3D12Resource *one : {in.colour, hud ? in.backbuffer : nullptr, hud ? in.uiColorAlpha : nullptr, in.depth, in.noWarpMask, read != nullptr ? read->colour.Get() : nullptr, read != nullptr ? read->near_by.Get() : nullptr,
				 mended ? in.fresh.colour : nullptr, mended ? in.fresh.motion : nullptr, mended ? in.fresh.mask : nullptr, mended ? in.fresh.before : nullptr, mended ? in.fresh.beforeMask : nullptr, mended ? in.fresh.beforeDepth : nullptr})
		{
			device_->CreateShaderResourceView(one, one != nullptr ? nullptr : &none, at);
			at.ptr += p.step;
		}
		D3D12_UNORDERED_ACCESS_VIEW_DESC nothing = {};
		nothing.Format = DXGI_FORMAT_R32_FLOAT;
		nothing.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
		const auto view = [&](ID3D12Resource *one, DXGI_FORMAT format) {
			nothing.Format = format;
			device_->CreateUnorderedAccessView(one, nullptr, one != nullptr ? nullptr : &nothing, at);
			at.ptr += p.step;
		};
		view(in.output, DXGI_FORMAT_R8G8B8A8_UNORM);
		view(icons ? p.cover[now].Get() : nullptr, DXGI_FORMAT_R32_FLOAT);
		view(icons ? p.cover[(now + 2) % 3].Get() : nullptr, DXGI_FORMAT_R32_FLOAT);
		view(icons ? p.kind[now].Get() : nullptr, DXGI_FORMAT_R32_FLOAT);
		view(icons ? p.kind[(now + 2) % 3].Get() : nullptr, DXGI_FORMAT_R32_FLOAT);
		view(write != nullptr ? write->colour.Get() : nullptr, DXGI_FORMAT_R8G8B8A8_UNORM);
		view(icons ? p.aside.Get() : nullptr, DXGI_FORMAT_R32_FLOAT);
		view(icons ? p.look.Get() : nullptr, DXGI_FORMAT_R32_UINT);
		view(write != nullptr ? write->near_by.Get() : nullptr, DXGI_FORMAT_R16G16_FLOAT);
		D3D12_UNORDERED_ACCESS_VIEW_DESC cells = {};
		cells.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
		cells.Buffer.NumElements = WORK * 5;
		cells.Buffer.StructureByteStride = 16;
		device_->CreateUnorderedAccessView(plated ? p.soft.Get() : nullptr, nullptr, &cells, at);
		at.ptr += p.step;
		cells.Buffer.NumElements = LANES;
		device_->CreateUnorderedAccessView(p.lanes.Get(), nullptr, &cells, at);
		float *const between = reinterpret_cast<float *>(p.map + (256ull * SETS + static_cast<uint64_t>(BETWEEN) * set));
		memset(between, 0, BETWEEN);
		return Set{set, between};
	};
	const Pass::Plate *old_plate = nullptr, *new_plate = nullptr;
	float to_old[32] = {}, to_new[32] = {};
	const uint32_t old_at = at_plate;
	if (plated && to_plate(at_plate, to_old))
		old_plate = &p.plates[at_plate];
	if (renewing)
	{
		at_plate = (at_plate + 1) % PLATES;
		Pass::Plate &mine = p.plates[at_plate];
		memcpy(mine.drawn, drawn, sizeof(drawn));
		mine.placed = in.place != nullptr;
		if (mine.placed)
			memcpy(mine.pos, in.place, sizeof(mine.pos));
		mine.at_ms = ms;
		p.plate = at_plate;
		new_plate = &mine;
		to_plate(at_plate, to_new);
	}
	const Pass::Plate *const warp_plate = renewing ? new_plate : old_plate;
	lastPlate_ = warp_plate != nullptr ? static_cast<int>(at_plate) : -1;
	lastHud_ = icons ? static_cast<int>(now) : -1;
	Set making = {}, warping = describe(warp_plate, nullptr);
	const auto tell = [&](const Set &set, const float *cameras_to, bool have, uint32_t from, uint32_t to) {
		memcpy(set.between + 16, cameras_to, 64);
		const uint32_t told[4] = {have ? 1u : 0u, from * WORK, to * WORK, in.generated && in.noWarpMask != nullptr ? 1u : 0u};
		memcpy(set.between + 32, told, sizeof(told));
	};
	tell(warping, renewing ? to_new : to_old, warp_plate != nullptr, at_plate, at_plate);
	if (renewing)
	{
		making = describe(old_plate, new_plate);
		tell(making, to_old, old_plate != nullptr, old_at, at_plate);
	}
	if (icons)
	{
		fresh = p.at_ms != 0 && (p.always_fresh || ms - p.at_ms < 100);
		const float *const layout = in.hudWorldToView != nullptr ? in.hudWorldToView : in.renderedWorldToView;
		float laid[32];
		memcpy(laid, layout, 64);
		memcpy(laid + 16, in.renderedViewToClip, 64);
		if (p.at_ms == 0)
			memcpy(p.drawn, laid, sizeof(laid));
		buildMatrixBuffer(both, laid, laid + 16, p.drawn, p.drawn + 16);
		memcpy(warping.between, both, 64);
		buildMatrixBuffer(both, in.renderedWorldToView, in.renderedViewToClip, laid, laid + 16);
		memcpy(warping.between + 36, both, 64);
		if (!told_before)
		{
			memcpy(p.drawn, laid, sizeof(laid));
			p.at_ms = ms;
			p.turn = now;
		}
	}
	if (mended)
	{
		// (From one camera to the other, each where it stands.)
		const auto from_to = [](const float *from, const float *from_lens, const double *from_place, const float *to, const float *to_lens, const double *to_place, float *out) {
			float moved[16], its[32];
			memcpy(moved, from, 64);
			double step[3] = {}, far_off = 0;
			if (from_place != nullptr && to_place != nullptr)
				for (int k = 0; k < 3; k++)
				{
					step[k] = from_place[k] - to_place[k];
					far_off += step[k] * step[k];
				}
			// (Further than anything goes in one frame: it was put somewhere else.)
			if (far_off > 5.0 * 5.0)
				step[0] = step[1] = step[2] = 0;
			for (int k = 0; k < 3; k++)
				moved[12 + k] = static_cast<float>(from[12 + k] - (step[0] * from[k] + step[1] * from[4 + k] + step[2] * from[8 + k]));
			buildMatrixBuffer(its, moved, from_lens, to, to_lens);
			memcpy(out, its, 64);
		};
		from_to(own_frame.worldToView, own_frame.viewToClip, own_frame.place, own_frame.beforeWorldToView, own_frame.beforeViewToClip, own_frame.beforePlace, warping.between + 52);
		from_to(in.renderedWorldToView, in.renderedViewToClip, in.place, own_frame.worldToView, own_frame.viewToClip, own_frame.place, warping.between + 68);
		const uint32_t is[4] = {in.generated ? 1u : 2u, own_frame.motion != nullptr ? 1u : 0u, own_frame.before != nullptr && own_frame.beforeDepth != nullptr ? 1u : 0u, own_frame.firstPerson ? 1u : 0u};
		memcpy(warping.between + 84, is, sizeof(is));
		const float by[4] = {1.0f - own_frame.part, own_frame.motionScale[0], own_frame.motionScale[1], 0};
		memcpy(warping.between + 88, by, sizeof(by));
		from_to(own_frame.beforeWorldToView, own_frame.beforeViewToClip, own_frame.beforePlace, in.renderedWorldToView, in.renderedViewToClip, in.place, warping.between + 92);
		from_to(own_frame.worldToView, own_frame.viewToClip, own_frame.place, in.renderedWorldToView, in.renderedViewToClip, in.place, warping.between + 108);
		from_to(own_frame.beforeWorldToView, own_frame.beforeViewToClip, own_frame.beforePlace, own_frame.worldToView, own_frame.viewToClip, own_frame.place, warping.between + 124);
		if (renewing)
			memcpy(making.between + 52, warping.between + 52, 88 * 4);
	}
	const uint32_t set = warping.number;

	D3D12_GPU_VIRTUAL_ADDRESS cameras = 0;
	if (in.matrixBuffer != nullptr)
		cameras = in.matrixBuffer->GetGPUVirtualAddress();
	else
	{
		buildMatrixBuffer(both, in.targetWorldToView, in.targetViewToClip, in.renderedWorldToView, in.renderedViewToClip);
		memcpy(p.map + 256ull * set, both, sizeof(both));
		cameras = p.cameras->GetGPUVirtualAddress() + 256ull * set;
	}

	ID3D12DescriptorHeap *heaps[] = {p.heap.Get()};
	list->SetDescriptorHeaps(1, heaps);
	list->SetComputeRootSignature(p.signature.Get());
	const auto use = [&](const Set &one) {
		D3D12_GPU_DESCRIPTOR_HANDLE table = p.heap->GetGPUDescriptorHandleForHeapStart();
		table.ptr += static_cast<uint64_t>(one.number) * VIEWS * p.step;
		list->SetComputeRootDescriptorTable(0, table);
		list->SetComputeRootConstantBufferView(3, p.cameras->GetGPUVirtualAddress() + (256ull * SETS + static_cast<uint64_t>(BETWEEN) * one.number));
	};
	list->SetComputeRootConstantBufferView(1, cameras);
	const float how[12] = {static_cast<float>(in.width), static_cast<float>(in.height), static_cast<float>(in.depthWidth ? in.depthWidth : in.width),
		static_cast<float>(in.depthHeight ? in.depthHeight : in.height), in.noWarpMask ? static_cast<float>(in.maskWidth) : 0.0f,
		in.noWarpMask ? static_cast<float>(in.maskHeight) : 0.0f, hud ? 1.0f : 0.0f, in.depthInverted ? 1.0f : 0.0f, in.exact ? 1.0f : 0.0f,
		icons ? 1.0f : 0.0f, fresh ? 1.0f : 0.0f};
	list->SetComputeRoot32BitConstants(2, 12, how, 0);
	if (renewing)
	{
		D3D12_RESOURCE_BARRIER turn[2] = {}, done = {};
		done.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
		ID3D12Resource *const made[2] = {new_plate->colour.Get(), new_plate->near_by.Get()};
		const auto turn_to = [&](D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
			for (int i = 0; i < 2; i++)
			{
				turn[i].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
				turn[i].Transition = {made[i], D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
			}
			list->ResourceBarrier(2, turn);
		};
		const uint32_t across = plate_cells(in.width), down = plate_cells(in.height);
		turn_to(D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
		use(making);
		list->SetPipelineState(p.renew.Get());
		list->Dispatch(across * 2, down * 2, 1);
		turn_to(D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
		use(warping);
		list->SetPipelineState(p.gather.Get());
		list->Dispatch((across + 7) / 8, (down + 7) / 8, 1);
		list->SetPipelineState(p.fill.Get());
		for (int step = 1; step <= 256; step *= 2)
		{
			const float by = static_cast<float>(step);
			list->ResourceBarrier(1, &done);
			list->SetComputeRoot32BitConstants(2, 1, &by, 11);
			list->Dispatch((across + 7) / 8, (down + 7) / 8, 1);
		}
		list->ResourceBarrier(1, &done);
	}
	use(warping);
	if (icons && !told_before && !in.keepOnly)
	{
		D3D12_RESOURCE_BARRIER done = {};
		done.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; // (all of them)
		list->ResourceBarrier(1, &done);
		list->SetPipelineState(p.shrink.Get());
		list->Dispatch((in.width / 4 + 7) / 8, (in.height / 4 + 7) / 8, 1);
		list->ResourceBarrier(1, &done);
		list->SetPipelineState(p.settle.Get());
		list->Dispatch((in.width / 4 + 7) / 8, (in.height / 4 + 7) / 8, 1);
		list->ResourceBarrier(1, &done);
		list->SetPipelineState(p.judge.Get());
		list->Dispatch((in.width / 32 + 8) / 8, (in.height / 32 + 8) / 8, 1);
		list->ResourceBarrier(1, &done);
		for (int i = 0; i < 6; i++)
		{
			list->SetPipelineState(p.spread.Get());
			list->Dispatch((in.width / 32 + 8) / 8, (in.height / 32 + 8) / 8, 1);
			D3D12_RESOURCE_BARRIER swap[2] = {};
			for (int k = 0; k < 2; k++)
			{
				swap[k].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
				swap[k].Transition.pResource = k == 0 ? p.aside.Get() : p.kind[now].Get();
				swap[k].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
				swap[k].Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
				swap[k].Transition.StateAfter = k == 0 ? D3D12_RESOURCE_STATE_COPY_SOURCE : D3D12_RESOURCE_STATE_COPY_DEST;
			}
			list->ResourceBarrier(2, swap);
			list->CopyResource(p.kind[now].Get(), p.aside.Get());
			for (D3D12_RESOURCE_BARRIER &one : swap)
				std::swap(one.Transition.StateBefore, one.Transition.StateAfter);
			list->ResourceBarrier(2, swap);
		}
		list->ResourceBarrier(1, &done);
		list->SetPipelineState(p.halo.Get());
		list->Dispatch((in.width / 4 + 7) / 8, (in.height / 4 + 7) / 8, 1);
		list->ResourceBarrier(1, &done);
		list->SetPipelineState(p.note.Get());
		list->Dispatch((in.width + 7) / 8, (in.height + 7) / 8, 1);
		list->ResourceBarrier(1, &done);
	}
	if (mended && in.generated && !in.prepareOnly && !in.keepOnly)
	{
		D3D12_RESOURCE_BARRIER done = {}, look_at = {};
		done.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
		list->ResourceBarrier(1, &done);
		list->SetPipelineState(p.check.Get());
		list->Dispatch(1, 1, 1);
		list->ResourceBarrier(1, &done);
		const uint32_t across = ((in.width + 15) / 16 + 7) / 8, down = ((in.height + 15) / 16 + 7) / 8;
		list->SetPipelineState(p.lane.Get());
		list->Dispatch(across, down, 1);
		list->SetPipelineState(p.reach.Get());
		for (int step = 0; step < 4; step++)
		{
			const float by = static_cast<float>(step);
			list->ResourceBarrier(1, &done);
			list->SetComputeRoot32BitConstants(2, 1, &by, 11);
			list->Dispatch(across, down, 1);
		}
		list->ResourceBarrier(1, &done);
		if (p.told_map != nullptr)
		{
			look_at.Transition = {p.lanes.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE};
			list->ResourceBarrier(1, &look_at);
			list->CopyBufferRegion(p.told.Get(), 0, p.lanes.Get(), 16ull * TOLD, 48);
			std::swap(look_at.Transition.StateBefore, look_at.Transition.StateAfter);
			list->ResourceBarrier(1, &look_at);
		}
	}
	if (!in.keepOnly && !in.prepareOnly)
	{
		list->SetPipelineState(p.pipeline.Get());
		list->Dispatch((in.width + 7) / 8, (in.height + 7) / 8, 1);
	}
	if (width_ != in.width || height_ != in.height)
	{
		width_ = in.width;
		height_ = in.height;
		logf("Frame Warp: open warp: first warp at %ux%u (depth %.0fx%.0f, HUD %s, mask %s)", width_, height_, how[2], how[3], hud ? "kept apart" : "in the picture",
			in.noWarpMask ? "yes" : "no");
	}
	status_ = "ok";
	return true;
}
