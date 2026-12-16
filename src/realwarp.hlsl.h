// The passes of realwarp.cpp, in one source (each is an entry of its own).
#pragma once
static const char REAL_SOURCE[] = R"HLSL(
Texture2D<float4> scene : register(t0);   // the game's newest frame, without its HUD
Texture2D<float4> layer : register(t1);   // the same with the HUD on it; how much the HUD covers, in alpha
Texture2D<float> depth : register(t2);
Texture2D<float4> motion : register(t3);
Texture2D<float> held_at : register(t4);  // what the camera holds (the gun, the arms, a sight's glass)
Texture2D<float> score_was : register(t5);
Texture2D<float4> scene_1 : register(t6); // the frame before it, and others before that
Texture2D<float> depth_1 : register(t7);
Texture2D<float> held_1 : register(t8);
Texture2D<float4> scene_2 : register(t9);
Texture2D<float> depth_2 : register(t10);
Texture2D<float> held_2 : register(t11);
Texture2D<float4> scene_3 : register(t12);
Texture2D<float> depth_3 : register(t13);
Texture2D<float> held_3 : register(t14);
Texture2D<uint> lands : register(t15);    // for each place of the picture being made: which of the frame's comes to lie there
Texture2D<float> cover : register(t16);   // the HUD's cover in cells of 4, this frame's and the last one's
Texture2D<float> cover_was : register(t17);
Texture2D<float2> known : register(t18);  // what of the HUD stays where it is: its cover, and how surely
Texture2D<float> goes : register(t19);    // the HUD in cells of 8: 1 goes with the world, 0 stays
Texture2D<float4> look : register(t20);   // what of the HUD stays, as it looks by itself
Texture2D<float> solid_at : register(t21);
Texture2D<float> goes_was : register(t22);
Texture2D<float4> scene_4 : register(t23); // (those past the first are further back, a piece of turn apart: see the host's side)
Texture2D<float> depth_4 : register(t24);
Texture2D<float> held_4 : register(t25);
Texture2D<float4> scene_5 : register(t26);
Texture2D<float> depth_5 : register(t27);
Texture2D<float> held_5 : register(t28);
Texture2D<float4> carried_by : register(t29); // how what is held moved on the screen, to where it was in the frame before
Texture2D<uint> held_lands : register(t30);  // the same for what is held
StructuredBuffer<uint> rest_told : register(t31); // `rest_count` once it is written
RWTexture2D<float4> result : register(u0);
RWTexture2D<float> solid_to : register(u1);
RWTexture2D<float> score_to : register(u2);
RWTexture2D<float> held_to : register(u3);
RWTexture2D<uint> lands_to : register(u4);
RWTexture2D<float> cover_to : register(u5);
RWTexture2D<float2> known_to : register(u6);
RWTexture2D<float> goes_to : register(u7);
RWTexture2D<float4> look_to : register(u8);
RWTexture2D<float> prior : register(u9);  // in cells of 32: how much of the HUD here was seen to stay, over the minutes
RWStructuredBuffer<int> facts : register(u10);
RWStructuredBuffer<uint> labels : register(u11);
RWStructuredBuffer<uint> parts : register(u12);
RWTexture2D<float4> carried_to : register(u13);
RWTexture2D<uint> held_lands_to : register(u14);
RWStructuredBuffer<uint> rest : register(u15);      // the places the quick shader left, each as its two numbers
RWStructuredBuffer<uint> rest_count : register(u16); // groups for them (three numbers, as the card takes them), and how many
struct Gap
{
	uint place;    // in the picture
	uint at;       // where in the newest frame it lies beside, 16 bits each way
	float closest; // nothing nearer than this is behind it; below 0, it is behind the gun
	uint over;     // what is laid over it: its colour, and how much
};
RWStructuredBuffer<Gap> gaps : register(u17);        // the same two for what `thorough` leaves to `mend`
StructuredBuffer<Gap> gaps_told : register(t32);
RWStructuredBuffer<uint> gaps_count : register(u18);
SamplerState smooth_clamp : register(s0);
cbuffer cameras : register(b0) { row_major float4x4 to_drawn; row_major float4x4 to_aimed; }; // (written as late as can be)
cbuffer how : register(b1)
{
	row_major float4x4 back[5];      // from the newest frame's camera to each of the ones before it
	row_major float4x4 forth[5];     // and from theirs to the newest one's
	row_major float4x4 to_hud;       // from the camera the frame was drawn with to the one its HUD was laid out with
	row_major float4x4 hud_before;   // from that to the HUD's of the frame before
	float2 size; float2 dsize;
	float2 motion_scale; float clip_z; float near_z;  // (distance: near_z / (depth - clip_z))
	float ahead;                     // how far past where the frame has it what moves by itself is shown, in frames (below 0: on its way there)
	uint frames;                     // how many earlier ones there are
	uint flags;                      // 1 motion vectors, 2 first person, 4 something but a turn, 8 a HUD, 16 the HUD was known before, 32 the picture's edge is drawn out
	float edge_history;
	float4 ages;                     // how many frames ago each of the earlier ones was (the last is always the one before)
	row_major float4x4 with_car;     // from the newest frame to the one before it, for what goes along with the car (or whoever is looked at from outside)
	float4 lens;                     // across, up, and where its middle is
	float4 anchor;                   // what is looked at from outside, as the camera has it (right, up, on); how far it may reach
};
#define HAS_MOTION (flags & 1)
#define FIRST_PERSON (flags & 2)
#define NOT_A_TURN (flags & 4)
#define HAS_HUD (flags & 8)
#define HUD_BEFORE (flags & 16)
#define DRAW_OUT (flags & 32)
#define CARRIES (flags & 64)     // seen from outside, and it is known where the car is
#define LINEAR_HUD (flags & 128) // the HUD was laid on in linear light (measured: to the rounding)
#define HOLDS (flags & 66)

float2 through(float2 uv, float d, float4x4 m, out bool seen)
{
	const float4 c = mul(float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, d, 1.0), m);
	seen = c.w > 1e-5;
	const float2 p = c.xy / max(c.w, 1e-5);
	return float2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);
}
float2 far_through(float2 uv, float4x4 m)
{
	bool seen;
	const float2 at = through(uv, clip_z, m, seen);
	return seen ? at : float2(-9.0, -9.0);
}
bool inside(float2 uv) { return all(uv > 0.0) && all(uv < 1.0); }
int2 cell(float2 uv, float2 whole) { return int2(clamp(uv * whole, 0.0, whole - 1.0)); }
float depth_at(float2 uv) { return depth[cell(uv, dsize)]; }
float metres(float d) { return near_z / max(d - clip_z, 1e-9); }
float2 moved(int2 p) { return motion[p].xy * motion_scale; } // (to where it was in the frame before, as a share of the picture)

// facts from here on: which cells of 16 of `held_lands` have anything near them. 33: cabin(), once a picture. 38 to 43: see `begin`. 34 to 37: how
// far in from each edge of the picture it is drawn out.
static const int TILES = 64;
#define IN_CABIN (facts[33] != 0)
static const float CAR_REACH = 5.0;

// --- What the camera holds ----------------------------------------------------
// facts: 0 places nearer than NEAR, 1 of those going as the world does, 2 and 3 the gun's motion summed (1/16 pixel), 4 over
// how many, 5 how far it reaches (mm); 8 that, kept; 9 what is near is no gun but goes with the world (a car's inside)
static const float NEAR = 0.75, FURTHEST = 1.15;
// The cockpit uses the walking camera. A dashboard spans both sides
// of the lower view, unlike an arm. Count sparse depth samples before
// classifying the foreground, even when the mouse has stopped.
bool has_grip()
{
	return facts[14] - facts[13] > dsize.x * 0.025 && facts[14] - facts[13] < dsize.x * 0.65;
}
bool looks_like_a_car()
{
	const int threshold = int(dsize.x * dsize.y / 64.0 * 0.018);
	const bool broad = facts[10] > threshold && facts[11] > threshold;
	// The driver's hands may also be very near. Translation gives stronger
	// evidence for a moving dashboard than the hand bounds in this case.
	return FIRST_PERSON && ((broad && facts[16] > threshold * 3) ||
		(!has_grip() && (broad || (facts[9] == 1 && facts[12] > threshold * 3))));
}
bool cabin() { return FIRST_PERSON && facts[38] > 0; }
[numthreads(1, 1, 1)]
void begin(uint3 id : SV_DispatchThreadID)
{
	// Clear sticky classification at cuts. Counters 10..12 are from
	// this frame only, consumed after the SOLID pass's UAV barrier.
	// What the last frame told about where the camera sits. A car's inside turns with the head and stays as the car drives; a
	// hand does neither, whatever is in it. So it is told only by a frame that did both, and kept until another tells otherwise.
	// (Before the first of those, by the shape of what is near: `looks_like_a_car`.)
	if (frames == 0)
		facts[38] = facts[43] = 0;
	else if (FIRST_PERSON && facts[39])
	{
		const int some = int(dsize.x * dsize.y / 64.0 * 0.012);
		if (!facts[43])
			facts[38] = 0;
		// (On both sides, or far more than goes by as the world does: something big may hide one side. One's own legs on the
		// pavement are neither.)
		if ((facts[40] > some && facts[41] > some) || (facts[42] > some * 3 && facts[42] > facts[44] * 3))
			facts[38] = min(max(facts[38], 0) + 3, 9);
		else if (facts[42] < some)
			facts[38] = max(facts[38] - 1, -9);
		facts[43] = 1;
	}
	else if (!facts[43])
		facts[38] = looks_like_a_car() ? 1 : 0;
	facts[39] = facts[40] = facts[41] = facts[42] = facts[44] = 0;
	facts[10] = facts[11] = facts[12] = facts[16] = 0;
	// Bounds of very near geometry. Only read after SOLID finishes.
	facts[13] = int(dsize.x);
	facts[14] = -1;
	facts[15] = int(dsize.y);
	if (frames == 0)
	{
		facts[8] = 750;
		facts[9] = 0;
	}
	else if (facts[4] > 60)
		facts[8] = clamp(facts[5] + 30, 750, 1150);
	else if (facts[8] < 750)
		facts[8] = 750;
	if (frames > 0 && facts[0] > 400)
		facts[9] = facts[1] * 10 > facts[0] * 7 ? 1 : facts[1] * 10 < facts[0] * 4 ? 0 : facts[9];
	// Retain the previous mean displacement in motion-grid pixels.
	facts[7] = -1;
	if (frames >= 2 && facts[6] > 20)
	{
		const uint2 bits = f32tof16(float2(facts[2], facts[3]) / (16.0 * facts[6]));
		facts[7] = asint(bits.x | (bits.y << 16));
	}
	[unroll] for (int i = 0; i < 7; i++)
		facts[i] = 0;
}
// What is held, whatever it is, is told from all else by how it moved. What stands in the world went by as the camera moved and
// turned; a car's inside, and one's own legs, as it turned; and what is held did neither. While nothing turns they look the
// same, and a place is what it was: it is followed back along its motion. Its shape and its size are never asked.
static const float HELD_REACH = 1.9;
int told_by_motion(float2 uv, float d, float2 mv, float z, bool car, bool before) // 1 held, -1 not, 0 cannot be told
{
	bool seen;
	const float2 went = mv * dsize, turned = (far_through(uv, back[0]) - uv) * dsize, stood = (through(uv, d, back[0], seen) - uv) * dsize;
	const float turn = length(turned), off_turn = length(went - turned), off_world = length(went - stood);
	if (turn > 4.0)
	{
		// (A gun that is whipped about may go nearly as the world does for a frame or two. As near as it is, hardly anything of
		// the world ever is, and that goes by exactly as it should: on foot, so near, only that is the world.)
		const bool close = !car && z < 0.6;
		if (off_turn < (close ? 0.04 * turn + 1.0 : (car ? 0.35 : 0.2) * turn) || off_world < (close ? 0.04 * turn + 1.0 : 0.15 * turn))
			return -1;
		if (close)
			return 1;
		return off_turn > 0.5 * turn && (car || off_world > 0.5 * turn) && length(went) < (before || (!car && z < NEAR) ? 0.7 : 0.45) * turn + 1.0 ? 1 : 0;
	}
	// (Walking straight on, the ground goes by and what is held does not; but in a car neither does its inside.)
	if (!car && z < NEAR && length(stood) > 6.0)
		return off_world < 0.15 * length(stood) ? -1 : length(went) < 0.5 * length(stood) ? 1 : 0;
	return 0;
}
// How surely it is held: 1, or a little less for each frame that spoke against it; below 0.91 it is not, and that is 0. (What is
// held sways by as much as a slow turn, and may go with it for a moment: one frame alone does not take it away.)
float held_by_motion(int2 p, float2 uv, float d, float z)
{
	if (z > HELD_REACH)
		return 0.0;
	const bool car = cabin();
	if (!HAS_MOTION || frames == 0)
		return !car && z < NEAR ? 1.0 : 0.0;
	const float2 mv = moved(p), was = uv + mv;
	float before = 0.0;
	bool there = false;
	if (all(abs(was - 0.5) < 0.7))
	{
		// (What came in past the picture's edge is what it hangs on.)
		const int2 q = cell(was, dsize);
		there = abs(metres(depth_1[q]) - z) < 0.04 + 0.09 * z;
		before = there && held_1[q] > 0.9 ? held_1[q] : 0.0;
	}
	const int told = told_by_motion(uv, d, mv, z, car, before > 0.0);
	if (told > 0)
		return 1.0;
	if (before == 0.0)
		return told == 0 && !there && !car && z < NEAR ? 1.0 : 0.0;
	bool seen;
	const float2 turned = far_through(uv, back[0]) - uv;
	const float turn = length(turned * dsize), off = min(length((mv - turned) * dsize), length((mv - through(uv, d, back[0], seen) + uv) * dsize));
	float less = 0.0;
	if (told < 0)
	{
		less = turn > 40.0 ? 0.05 : 0.02;
		// (At an outline the vectors are often those of what is behind it. The surface is asked a little further in, all round.)
		[loop] for (int k = 0; k < 4; k++)
		{
			static const int2 ways[4] = {int2(4, 0), int2(-4, 0), int2(0, 4), int2(0, -4)};
			const int2 q = clamp(p + ways[k], 0, int2(dsize) - 1);
			const float its = metres(depth[q]);
			if (abs(its - z) < 0.04 * z && told_by_motion((float2(q) + 0.5) / dsize, depth[q], moved(q), its, car, true) > 0)
				less = 0.0;
		}
	}
	else if (turn > 20.0 && length(mv * dsize) > off * (z < NEAR ? 1.2 : 0.7) + 1.0)
		less = 0.02;
	return before - less > 0.91 ? before - less : 0.0;
}
[numthreads(8, 8, 1)]
void solid(uint3 id : SV_DispatchThreadID)
{
	const int2 p = int2(id.xy);
	if (any(p >= int2(dsize)))
		return;
	solid_to[p] = 0.0;
	if (!HOLDS)
		return;
	const float z = metres(depth[p]);
	const float2 uv = (float2(p) + 0.5) / dsize;
	bool seen;
	if (CARRIES)
	{
		// The car that is driven: what is near its place, and goes along with it and not with the road. (While both do the same
		// it is what it was before.) Its rotation about the pivot is applied later in body_at.
		const float3 at = float3((float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0) - lens.zw) / lens.xy * z, z);
		if (length(at - anchor.xyz) > anchor.w || !HAS_MOTION || frames == 0)
			return;
		const float2 stood = (through(uv, depth[p], back[0], seen) - uv) * dsize, along = (through(uv, depth[p], with_car, seen) - uv) * dsize, went = moved(p) * dsize;
		const float2 then = uv + went / dsize;
		float is = inside(then) ? held_1[cell(then, dsize)] : 0.0;
		if (length(along - stood) > 2.0)
			is = length(went - along) < 0.25 * length(along - stood) + 1.0 ? 1.0 : 0.0; // (another car beside it goes nearly as it does)
		is = is > 0.5 ? 1.0 : 0.0;
		solid_to[p] = is;
		return;
	}
	if (frames > 0 && HAS_MOTION && all((p & 7) == 0) && z < 5.0 && uv.y > 0.45)
	{
		const float2 actual = uv + moved(p), wall = through(uv, depth[p], back[0], seen), interior = far_through(uv, back[0]);
		const float apart = length((interior - wall) * dsize);
		if (seen && length((interior - uv) * dsize) > 5.0 && apart > 5.0 && length((actual - wall) * dsize) < 0.3 * apart + 1.0)
			InterlockedAdd(facts[44], 1);
	}
	if (frames > 0 && HAS_MOTION && all((p & 7) == 0) && z < 1.65 && uv.y > 0.45)
	{
		// A nearby wall can fill both sides too. Reject samples which
		// follow camera translation more closely than head rotation.
		const float2 actual = uv + moved(p);
		const float2 wall = through(uv, depth[p], back[0], seen);
		const float2 interior = far_through(uv, back[0]);
		if (seen && length((actual - interior) * dsize) <= 2.0 + length((actual - wall) * dsize))
		{
			InterlockedAdd(facts[12], 1);
			if (length((actual - interior) * dsize) + 3.0 < 0.6 * length((actual - wall) * dsize))
				InterlockedAdd(facts[16], 1);
			if (uv.x < 0.27) InterlockedAdd(facts[10], 1);
			if (uv.x > 0.73) InterlockedAdd(facts[11], 1);
		}
		const float apart = length((interior - wall) * dsize);
		if (seen && length((interior - uv) * dsize) > 5.0 && apart > 5.0 && length((actual - interior) * dsize) < 0.3 * min(apart, length((interior - uv) * dsize)) + 1.0)
		{
			InterlockedAdd(facts[42], 1);
			if (uv.x < 0.27) InterlockedAdd(facts[40], 1);
			if (uv.x > 0.73) InterlockedAdd(facts[41], 1);
		}
	}
	if (frames > 0 && HAS_MOTION && all(p == 0))
	{
		// (Did the camera both turn and move on, by enough to tell?)
		const float2 turned = far_through(0.5, back[0]);
		facts[39] = length((turned - 0.5) * dsize) > 6.0 && length((through(0.5, near_z + clip_z, back[0], seen) - turned) * dsize) > 10.0 ? 1 : 0;
	}
	// What is very near low in the picture: for `looks_like_a_car`, until the motion has told.
	if (z < 0.46 && uv.y > 0.34 && all((p & 7) == 0))
	{
		InterlockedMin(facts[13], p.x);
		InterlockedMax(facts[14], p.x);
	}
	const float is_held = held_by_motion(p, uv, depth[p], z);
	solid_to[p] = is_held;
	if (is_held > 0.0 && HAS_MOTION && frames > 0 && all((p & 3) == 0))
	{
		const float2 went = moved(p) * dsize;
		InterlockedAdd(facts[6], 1);
		InterlockedAdd(facts[2], int(went.x * 16.0));
		InterlockedAdd(facts[3], int(went.y * 16.0));
	}
}
bool hand(Texture2D<float> held, float2 uv) // (with what is mixed of it into the pixels beside it)
{
	const float2 r = 1.5 / dsize;
	return held.SampleLevel(smooth_clamp, uv + float2(-r.x, -r.y), 0) > 0.01 || held.SampleLevel(smooth_clamp, uv + float2(r.x, -r.y), 0) > 0.01 ||
		held.SampleLevel(smooth_clamp, uv + float2(-r.x, r.y), 0) > 0.01 || held.SampleLevel(smooth_clamp, uv + r, 0) > 0.01;
}
// How what is held moved, at a place of it. (At its outline the vectors are often the world's: from further in.)
bool foreground(int2 p) { return solid_at[p] > 0.5; }
bool well_in(int2 q)
{
	const int2 last = int2(dsize) - 1;
	return foreground(clamp(q, 0, last)) && foreground(clamp(q + int2(2, 0), 0, last)) && foreground(clamp(q - int2(2, 0), 0, last)) &&
		foreground(clamp(q + int2(0, 2), 0, last)) && foreground(clamp(q - int2(0, 2), 0, last));
}
float2 its_motion(int2 p)
{
	if (well_in(p))
		return moved(p);
	[loop] for (int r = 2; r <= 6; r += 2)
		[loop] for (int k = 0; k < 8; k++)
		{
			static const int2 ways[8] = {int2(0, 1), int2(1, 0), int2(-1, 0), int2(0, -1), int2(1, 1), int2(-1, 1), int2(1, -1), int2(-1, -1)};
			const int2 q = clamp(p + ways[k] * r, 0, int2(dsize) - 1);
			if (well_in(q))
				return moved(q);
		}
	return moved(p);
}
// A sight's glass has no depth and no motion of its own, and the game marks it nowhere (its mask for the upscaler is empty).
// It is found by its colour: each place over the gun is held against the same place of the world in an earlier frame, one in
// which it stood clear of the gun and all that is on it. What stands still looks the same there to within a hundredth; what
// does not is seen through something. (Against the last frame only, it was seen through the same glass both times, and the
// middle of a sight was taken for the world.) `score`: how surely it is the gun's, kept on the gun.
bool clear_of_gun(Texture2D<float> its_held, float2 at)
{
	[unroll] for (int i = 0; i <= 6; i++)
		if (hand(its_held, at + float2(0.0, i / 44.0)))
			return false;
	return true;
}
float3 patch(Texture2D<float4> pic, float2 at)
{
	const float2 r = 2.0 / dsize;
	return (pic.SampleLevel(smooth_clamp, at + float2(r.x, r.y), 0).rgb + pic.SampleLevel(smooth_clamp, at + float2(-r.x, r.y), 0).rgb +
		pic.SampleLevel(smooth_clamp, at + float2(r.x, -r.y), 0).rgb + pic.SampleLevel(smooth_clamp, at - r, 0).rgb) * 0.25;
}
bool against(Texture2D<float4> pic, Texture2D<float> its_depth, Texture2D<float> its_held, float4x4 there, float2 uv, float d, out float told, out float sure)
{
	told = sure = 0.0;
	bool seen;
	const bool rigid = cabin() && metres(d) < 2.4; // (the car's inside only turns)
	const float4 c = mul(float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, rigid ? clip_z : d, 1.0), there);
	const float2 from = through(uv, rigid ? clip_z : d, there, seen);
	if (!seen || !inside(from) || length((from - uv) * dsize) < 6.0 || !clear_of_gun(its_held, from))
		return false;
	// (And it was not behind something else.)
	const float was = its_depth[cell(from, dsize)], should = rigid ? d : c.z / c.w;
	if (abs(was - should) > 0.04 * max(should, 1e-6) + 1e-7)
		return false;
	float off = 0.0, most = 0.0, drop = 0.0;
	[loop] for (int k = 0; k < 9; k++)
	{
		const float2 by = (float2(k % 3, k / 3) - 1.0) * 2.0 / dsize;
		const float3 is = scene.SampleLevel(smooth_clamp, uv + by, 0).rgb, then = pic.SampleLevel(smooth_clamp, from + by, 0).rgb;
		off += dot(abs(is - then), 1.0 / 3.0);
		most += dot(max(is, then), 1.0 / 3.0);
		drop += dot(then - is, 1.0 / 3.0);
	}
	off /= 9.0;
	most /= 9.0;
	drop /= 9.0;
	sure = saturate(most / 0.08);
	// (Glass takes light away. What adds some, the gun's own glow on the ground, has to be plain: a sight's lit rim or its mark.)
	told = clamp(max(drop / (most + 0.02) - 0.16, (off / (most + 0.02) - 0.34) * 0.75) * 8.0, -1.0, 1.0);
	// What is dark by itself and moves (one's own shadow, whoever walks by) was beside this place then, as it looks now. Glass was
	// nowhere near it: only its tint on what is behind it looks so.
	if (told > 0.0)
	{
		const float3 is = patch(scene, uv);
		[loop] for (int n = 0; n < 32; n++)
		{
			static const float2 ways[8] = {float2(1, 0), float2(-1, 0), float2(0, 1), float2(0, -1), float2(0.7, 0.7), float2(-0.7, 0.7), float2(0.7, -0.7), float2(-0.7, -0.7)};
			const float2 q = from + ways[n & 7] * (n < 8 ? 10.0 : n < 16 ? 24.0 : n < 24 ? 52.0 : 110.0) * (dsize.y / 1080.0) / dsize;
			if (inside(q) && !hand(its_held, q) && all(abs(patch(pic, q) - is) < 0.025 + 0.05 * is))
				return false;
		}
	}
	return true;
}
[numthreads(8, 8, 1)]
void glass(uint3 id : SV_DispatchThreadID)
{
	const int2 p = int2(id.xy), whole = int2(dsize);
	if (any(p >= whole))
		return;
	score_to[p] = 0.0;
	if (!FIRST_PERSON)
		return;
	const float2 uv = (float2(p) + 0.5) / dsize;
	// (Only over the gun, and beside what stands on it.)
	const int reach = max(whole.y / 6, 8), step = max(whole.y / 270, 1);
	bool over = false;
	int2 stand = p;
	[loop] for (int i = step; i < reach && !over; i += step)
	{
		stand = p + int2(0, i);
		over = stand.y < whole.y && foreground(stand);
	}
	if (foreground(p) || !over)
		return;
	const bool near_gun = stand.y - p.y < whole.y / 15;
	// (It goes as what it stands on does: the whole gun's motion is another, as it is raised.)
	const float2 then = uv + (HAS_MOTION ? its_motion(stand) : 0.0);
	float known_score = frames > 0 && inside(then) ? score_was.SampleLevel(smooth_clamp, then, 0) : 0.0;
	if (abs(known_score)<0.0002) known_score=0;
	float told = 0.0, sure = 0.0;
	const float d = depth[p];
	bool any_of = false;
#define AGAINST(n, pic, dep, hel) if (!any_of && frames > n) any_of = against(pic, dep, hel, back[n], uv, d, told, sure);
	AGAINST(0, scene_1, depth_1, held_1)
	AGAINST(1, scene_2, depth_2, held_2)
	AGAINST(2, scene_3, depth_3, held_3)
	AGAINST(3, scene_4, depth_4, held_4)
	AGAINST(4, scene_5, depth_5, held_5)
	// Once the pane is established, a patch of darker ground just outside
	// its outline must persist in sight coordinates before it can enlarge it.
	if (any_of)
	{
		bool confirm = !near_gun;
		if (frames > 1 && near_gun && known_score < 0.2 && told > 0.0 && inside(then))
		{
			const float2 dy = float2(0, 1.0 / 45.0);
			confirm = max(score_was.SampleLevel(smooth_clamp, then + dy, 0),
				score_was.SampleLevel(smooth_clamp, then + dy * 2.0, 0)) > 0.45;
		}
		const float rise = known_score < 0.2 && confirm ? 0.14 : 0.6;
		known_score = lerp(known_score, told, (told > known_score ? rise : 0.3) * sure);
	}
	// Distinguish unobserved pixels above the foreground from the
	// rest of the scene. Zero still means no foreground support.
	score_to[p] = known_score == 0 ? 0.0001 : known_score;
}
float score_near(float2 at, float2 px)
{
	return max(max(score_was.SampleLevel(smooth_clamp, at, 0), score_was.SampleLevel(smooth_clamp, at + float2(2.0, 2.0) * px, 0)), max(score_was.SampleLevel(smooth_clamp, at + float2(-2.0, 2.0) * px, 0),
		max(score_was.SampleLevel(smooth_clamp, at + float2(2.0, -2.0) * px, 0), score_was.SampleLevel(smooth_clamp, at + float2(-2.0, -2.0) * px, 0))));
}
// Store motion separately from the curvature of its path. The endpoints
// remain exact. A constant-acceleration arc spreads sudden changes of
// direction over both display intervals instead of one. Limit corrections
// at occlusions and when an animation changes abruptly.
float4 trajectory(int2 p)
{
	float2 mv = its_motion(p);
	float2 bend = 0;
	if (FIRST_PERSON && facts[6] > 20)
	{
		const float2 mean = float2(facts[2], facts[3]) / (16.0 * facts[6]) / dsize;
		// Do not carry recovered fragments away on a scenery vector.
		if (solid_at[p] < 0.5 && length((mv - mean) * size) > 0.009 * size.y + length(mean * size) * 0.5)
			mv = mean;
		const float2 prev = (float2(p) + 0.5) / dsize + mv;
		if (frames >= 2 && facts[7] != -1)
		{
			const uint packed = asuint(facts[7]);
			const float2 last = f16tof32(uint2(packed & 65535, packed >> 16)) / dsize;
			const float2 common = (mean - last) * size;
			const int2 c = cell(prev, dsize);
			float2 change = common;
			// Bound local deviations from the mean acceleration, not the
			// whole swing. The muzzle and grip still move independently.
			if (inside(prev) && held_1[c] > 0.9)
			{
				const float2 local = (mv - carried_by[c].xy) * size - common;
				change += local * min(1.0, (16.0 * size.y / 2160.0) / max(length(local), 0.001));
			}
			const float unit = size.y / 2160.0;
			const float speed = length(mv * size);
			const float limit = min(14.0 * unit, 2.0 * unit + speed * 0.08);
			const float gain = lerp(0.125, 0.085, smoothstep(40 * unit, 120 * unit, speed));
			bend = change * min(gain, limit / max(length(change), 0.001)) / size;
		}
	}
	return float4(mv, bend);
}
float2 held_step(int2 p)
{
	const float4 path = carried_by[p];
	return ahead * (path.xy + 4.0 * (1.0 + ahead) * path.zw);
}

// A tinted surface can be indistinguishable from dark scenery for
// part of a turn. Extend confident observations along a connected patch
// of similar colour, stopping at a contrast edge or opaque geometry.
bool connected_pane(int2 p,float2 uv,float unit)
{
	const float3 c=scene.SampleLevel(smooth_clamp,uv,0).rgb;
	const float peak=max(c.r,max(c.g,c.b));
	if(peak>0.48) return false;
	int votes=0;
	[loop] for(int i=0;i<8;i++)
	{
		static const int2 axes[8]={int2(0,1),int2(0,-1),int2(1,0),int2(-1,0),
			int2(1,1),int2(-1,1),int2(1,-1),int2(-1,-1)};
		const int2 axis=axes[i];
		int count=0;
		[loop] for(int j=1;j<=12;j++)
		{
			const int2 q=p+axis*int(round(j*3.0*unit));
			if(any(q<0)||any(q>=int2(dsize))||foreground(q)) break;
			const float3 other=scene.SampleLevel(smooth_clamp,(q+0.5)/dsize,0).rgb;
			if(any(abs(c-other)>0.036+0.13*peak)) break;
			if(score_was[q]>0.23)
			{
				count++;
				if(count==2)
				{
					const int2 side=int2(-axis.y,axis.x)*max(2,int(4*unit));
					if(peak<0.24 && score_was[clamp(q+side,0,int2(dsize)-1)]>0.24 && score_was[clamp(q-side,0,int2(dsize)-1)]>0.24) return true;
					votes++;
					break;
				}
			}
		}
		if(votes==2) return true;
		if(i==3 && peak>0.24) break;
	}
	return false;
}
// The two together.
[numthreads(8, 8, 1)]
void hold(uint3 id : SV_DispatchThreadID)
{
	const int2 p = int2(id.xy), whole = int2(dsize);
	if (any(p >= whole))
		return;
	held_to[p] = 0.0;
	carried_to[p] = 0.0;
	if (!HOLDS)
		return;
	if (foreground(p))
	{
		held_to[p] = solid_at[p];
		carried_to[p] = trajectory(p);
		return;
	}
	const float2 px = 1.0 / dsize, uv = (float2(p) + 0.5) * px;
	const float unit = max(dsize.y / 1080.0, 0.5);
	if (CARRIES)
	{
		// (Its windows, and the wheels, which go round: what it has on all four sides is of it.)
		int2 last = p;
		[loop] for (int k = 0; k < 4; k++)
		{
			const int2 by = k == 0 ? int2(0, -1) : k == 1 ? int2(-1, 0) : k == 2 ? int2(1, 0) : int2(0, 1);
			bool met = false;
			int off = 1;
			[loop] for (int i = 0; i < 16 && !met; i++)
			{
				const int2 q = p + by * off;
				if (any(q < 0) || any(q >= whole))
					break;
				met = solid_at[q] > 0.5;
				if (met)
					last = q;
				off += 1 + off / 4;
			}
			if (!met)
				return;
		}
		held_to[p] = 1.0;
		carried_to[p] = trajectory(last);
		return;
	}
	// Recover motion-vector dropouts only on a continuous near surface.
	// Opposing taps must agree on both ownership and depth, so this
	// cannot close an opening showing distant scenery between two bars.
	const float surface = metres(depth[p]);
	if (surface < HELD_REACH && facts[6] > 20)
	{
		[loop] for (int axis=0;axis<2;axis++)
		{
			const int2 by = (axis==0 ? int2(1,0) : int2(0,1))*max(2,whole.y/180);
			const int2 a=clamp(p-by,0,whole-1), b=clamp(p+by,0,whole-1);
			if (foreground(a) && foreground(b) &&
				max(abs(metres(depth[a])-surface),abs(metres(depth[b])-surface)) < 0.015+0.05*surface)
			{
				held_to[p]=0.96;
				carried_to[p]=(trajectory(a)+trajectory(b))*0.5;
				return;
			}
		}
	}
	if (score_was[p] == 0.0 || frames == 0)
		return;
	bool joined=false;
	[branch] if(score_was[p]>-0.31 && score_was[p]<0.2) joined=connected_pane(p,uv,unit);
	if (score_was[p] < 0.2 && !joined)
	{
		if (abs(score_was[p]) < 0.0002) return;
		// (What lies between two parts of it, or between it and the gun, is of it too.)
		bool within = false;
		[loop] for (int way = 0; way < 2 && !within; way++)
		{
			const float2 by = (way == 0 ? float2(1.0, 0.0) : float2(0.0, 1.0)) * px * unit;
			int found = 0, glassy = 0;
			[loop] for (int side = -1; side <= 1; side += 2)
				[loop] for (int i = 1; i <= 12; i++)
				{
					const float2 at = uv + by * (side * i * 3.0);
					const bool is_glass = score_near(at, px * unit) > 0.2;
					if (is_glass || foreground(cell(at, dsize)))
					{
						found++;
						glassy += is_glass ? 1 : 0;
						break;
					}
				}
			within = found == 2 && glassy >= (way == 0 ? 2 : 1);
		}
		if (!within)
			return;
	}
	int all_of = 0;
	[loop] for (int k = 0; k < 25; k++)
		all_of += score_was.SampleLevel(smooth_clamp, uv + (float2(k % 5, k / 5) - 2.0) * 6.0 * unit * px, 0) > 0.2 ? 1 : 0;
	if (all_of < 5 && !joined)
		return;
	// (A sight sits on something held. With none of that under it, it is another thing seen through: a car's lamp, a window.)
	const int step = max(whole.y / 270, 1);
	[loop] for (int n = step; n < max(whole.y / 6, 8) + step * 4; n += step)
		if (p.y + n < whole.y && foreground(p + int2(0, n)))
		{
			held_to[p] = 0.8;
			carried_to[p] = trajectory(p + int2(0, n));
			return;
		}
}

// --- The world ----------------------------------------------------------------
// Where a place of the frame comes to lie in the picture. What stands in the world: where the cameras have it. What goes its
// own way is taken on along it, as far as the picture is past the frame.
float4 clip_point(float2 uv, float d)
{
	return float4(uv * float2(2, -2) + float2(-1, 1), d, 1);
}
float2 screen_point(float4 p) { return p.xy / max(p.w, 1e-5) * float2(0.5, -0.5) + 0.5; }

// Recover both endpoints in one camera's homogeneous coordinates. Scaling by
// distance before interpolation preserves perspective for traffic passing close by.
float2 comes_to(float2 uv, float d, out bool seen)
{
	if (ahead != 0.0 && HAS_MOTION && frames > 0)
	{
		// Cabin movement follows head rotation, but translating the car
		// through its own dashboard tears the steering wheel and pillars.
		// Undo camera rotation in the previous ray, interpolate only the
		// local motion and then apply the latest head turn.
		const float2 mv = moved(cell(uv, dsize));
		const float2 local = far_through(uv + mv, forth[0]) - uv;
		// (The dashboard and the bonnet reach further than any set distance: told by whether it went with the car.)
		if (FIRST_PERSON && IN_CABIN && metres(d) < CAR_REACH && (metres(d) < 1.2 ||
			length(local * size) < 1.0 + 0.5 * length((mv - (through(uv, d, back[0], seen) - uv)) * size)))
		{
			const float2 q = length(local) < 0.15 ? uv - ahead * local : uv;
			return through(q, clip_z, to_aimed, seen);
		}
		const float2 prev = uv + mv;
		const float2 own = mv - (through(uv, d, back[0], seen) - uv);
		if (seen && length(own) < 0.25)
		{
			const float weight = -ahead * saturate(length(own * size) - 0.5);
			if (weight > 0.0 && inside(prev))
			{
				const float old = depth_1[cell(prev, dsize)];
				const float ratio = metres(old) / metres(d);
				const float4 before = mul(clip_point(prev, old), forth[0]) * ratio;
				if (before.w > 0.55 && before.w < 1.65 && held_1[cell(prev, dsize)] < 0.5)
				{
					const float4 target = mul(lerp(clip_point(uv, d), before, weight), to_aimed);
					seen = target.w > 1e-5;
					return screen_point(target);
				}
			}
			// (It was behind the gun, or past the picture's edge, and how far off it was is not known: as far as now. Moved by
			// its share of the picture only, it came to lie beside its own other parts.)
			if (weight > 0.0 && FIRST_PERSON)
			{
				const float4 target = mul(lerp(clip_point(uv, d), mul(clip_point(prev, d), forth[0]), weight), to_aimed);
				seen = target.w > 1e-5;
				return screen_point(target);
			}
			uv += own * weight;
		}
	}
	return through(uv, d, to_aimed, seen);
}
// Rotate the body about its pivot. Subtracting the pivot in homogeneous
// coordinates leaves a direction, so camera translation drops out exactly.
// Relative suspension and steering motion still come from the game.
float2 body_at(float2 uv, float d, float2 mv)
{
	const float4 centre = float4(anchor.xy * lens.xy + anchor.z * lens.zw,
		near_z + anchor.z * clip_z, anchor.z) / metres(d);
	const float4 ray = clip_point(uv, d) - centre;
	const float2 turned = screen_point(mul(ray, to_aimed) + centre);
	const float2 previous = screen_point(mul(ray, with_car) + centre);
	return turned - ahead * (uv + mv - previous);
}
// Each place of the frame is sent to where it comes to lie: the nearest one stays there.
static const uint NOTHING = 0;
[numthreads(8, 8, 1)]
void wipe(uint3 id : SV_DispatchThreadID)
{
	lands_to[id.xy] = NOTHING;
	held_lands_to[id.xy] = NOTHING;
	if (all((id.xy & 15) == 0))
	{
		uint w, h;
		lands_to.GetDimensions(w, h);
		facts[TILES + id.x / 16 + id.y / 16 * ((w + 15) / 16)] = 0;
	}
}
[numthreads(8, 8, 1)]
void land(uint3 id : SV_DispatchThreadID)
{
	uint w, h;
	lands_to.GetDimensions(w, h);
	if (any(id.xy >= uint2(w, h)))
		return;
	const float2 uv = (float2(id.xy) + 0.5) / float2(w, h);
	const float d = depth_at(uv);
	// (The nearness in ten bits, evenly by the share; the place in eleven and eleven.)
	const uint near = uint(clamp(log2(max(d, 1e-6)) * 48.0 + 1000.0, 1.0, 1023.0));
	const int2 c = cell(uv, dsize);
	if (held_at[c] > 0.0)
	{
		const float2 its = CARRIES ? body_at(uv, d, carried_by[c].xy) : uv - held_step(c);
		if ((CARRIES || ahead != 0.0) && inside(its))
		{
			// Only pixels within two landing cells can see this sample.
			// Mark those tiles so empty sky and road skip the 13 probes.
			const int2 dst = int2(its * float2(w, h));
			InterlockedMax(held_lands_to[dst], near << 22 | id.y << 11 | id.x);
			const int2 lo = max(dst - 2, 0) / 16, hi = min(dst + 2, int2(w, h) - 1) / 16;
			[loop] for (int y = lo.y; y <= hi.y; ++y)
				[loop] for (int x = lo.x; x <= hi.x; ++x)
					InterlockedOr(facts[TILES + x + y * ((w + 15) / 16)], 1);
		}
		return;
	}
	bool seen;
	const float2 to = comes_to(uv, d, seen);
	if (!seen || !inside(to))
		return;
	InterlockedMax(lands_to[uint2(to * float2(w, h))], near << 22 | id.y << 11 | id.x);
}
float3 sharp(Texture2D<float4> from, float2 uv)
{
	const float2 at = uv * size, middle = floor(at - 0.5) + 0.5, f = at - middle;
	const float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f)), w1 = 1.0 + f * f * (-2.5 + 1.5 * f), w2 = f * (0.5 + f * (2.0 - 1.5 * f)), w3 = f * f * (-0.5 + 0.5 * f);
	const float2 w12 = w1 + w2, p0 = (middle - 1.0) / size, p12 = (middle + w2 / w12) / size, p3 = (middle + 2.0) / size;
	const float3 c = from.SampleLevel(smooth_clamp, p12, 0).rgb;
	const float3 u = from.SampleLevel(smooth_clamp, float2(p12.x, p0.y), 0).rgb, l = from.SampleLevel(smooth_clamp, float2(p0.x, p12.y), 0).rgb;
	const float3 r = from.SampleLevel(smooth_clamp, float2(p3.x, p12.y), 0).rgb, d = from.SampleLevel(smooth_clamp, float2(p12.x, p3.y), 0).rgb;
	const float wc = w12.x * w12.y, wu = w12.x * w0.y, wl = w0.x * w12.y, wr = w3.x * w12.y, wd = w12.x * w3.y;
	const float3 sum = (c * wc + u * wu + l * wl + r * wr + d * wd) / (wc + wu + wl + wr + wd);
	return clamp(sum, min(c, min(min(u, l), min(r, d))), max(c, max(max(u, l), max(r, d))));
}
// The place in the frame that comes to lie at `to`, from a guess. `near`: how near it is; below 0, there is none.
float2 settle_on(float2 to, float2 guess, out float near, inout float nearest)
{
	float2 at = guess;
	float before = 1e9, by = 1.0;
	near = -1.0;
	[loop] for (int i = 0; i < 9; i++)
	{
		if (!inside(at) || (HOLDS && held_at[cell(at, dsize)] > 0.0))
			return at;
		const float d = depth_at(at);
		nearest = max(nearest, d);
		bool seen;
		const float2 off = to - comes_to(at, d, seen);
		if (!seen)
			return at;
		const float far_off = length(off * size);
		if (far_off < 0.35)
		{
			near = d;
			return at;
		}
		// (A surface seen from its side spreads: whole steps go past the place again and again.)
		if (far_off > before * 0.6)
			by *= 0.5;
		before = far_off;
		if (i == 8 || (i > 3 && by == 1.0))
		{
			// (At an outline the depth's steps are coarser than the picture's.)
			if (far_off < 1.2)
				near = d;
			return at;
		}
		at += off * by;
	}
	return at;
}
// What lies beside a gap and goes its own way, for what is to be put into it: how far it went since the frame before (a
// share of the picture), and how near it is. `its` is 0 where all stands still.
struct Goer { float2 went; float its; };
// The same place in one of the frames before: what is behind the gun, or behind what has moved away.
// `age`: how many frames ago that was. A thing that moves was elsewhere then: it is looked for there (`follow`), and what
// looks like it but is taken for standing still is refused. Without that a car behind the gun was drawn twice.
bool earlier_one(Texture2D<float4> from, Texture2D<float> its_depth, Texture2D<float> its_held, float4x4 there, float4x4 here, float2 far_place, float2 to, float closest, float age, Goer goer, bool follow, out float2 where)
{
	const float2 went = follow ? goer.went * (age + ahead) : 0.0;
	float2 at = far_through(far_place, there) + went;
	where = at;
	const float4x4 on = mul(here, to_aimed);
	[loop] for (int i = 0; i < 5; i++)
	{
		if (!inside(at))
			return false;
		const float d = its_depth[cell(at, dsize)];
		// (The inside of a car stays with the camera as it drives.)
		const bool rigid = IN_CABIN && metres(d) < 2.4;
		bool seen;
		const float2 off = to - (through(at, rigid ? clip_z : d, on, seen) - went);
		if (!seen)
			return false;
		if (length(off * size) < (i == 4 ? 1.5 : 0.5))
		{
			if (d > closest || hand(its_held, at))
				return false;
			const bool like_it = goer.its > 0.0 && abs(log2(metres(d) / metres(goer.its))) < 0.4;
			if (like_it != follow)
				return false;
			// (At the outline of something nearer its colour is in the pixels beside it: dots of it were left behind.)
			const float2 px = 1.5 / dsize;
			const float edge = max(max(its_depth[cell(at + float2(px.x, 0.0), dsize)], its_depth[cell(at - float2(px.x, 0.0), dsize)]),
				max(its_depth[cell(at + float2(0.0, px.y), dsize)], its_depth[cell(at - float2(0.0, px.y), dsize)]));
			if (inside(far_place) && metres(edge) < metres(d) * 0.8)
				return false;
			// (Would it still be seen where it was, the newest frame shows what is behind it there: then it has gone.)
			const float4 is = mul(float4(at.x * 2.0 - 1.0, 1.0 - at.y * 2.0, rigid ? clip_z : d, 1.0), here);
			const float2 still = float2(is.x / is.w * 0.5 + 0.5, 0.5 - is.y / is.w * 0.5) - (follow ? goer.went * age : 0.0);
			if (is.w > 1e-5 && inside(still) && depth_at(still) < (rigid ? d : is.z / is.w) * 0.96 - 1e-7)
				return false;
			where = at;
			return true;
		}
		at += off;
	}
	return false;
}
// The first place from `at` on along `by` that shows something as far as `closest`, or further: exactly where it begins
// (found in steps, it would show as stairs). In pixels; below 0, there is none.
float begins(float2 at, float2 by, float closest)
{
	float far_off = 3.0;
	[loop] for (int i = 0; i < 18; i++)
	{
		const float2 q = at + by * far_off;
		if (!inside(q))
			return -1.0;
		// (Near enough for a step; the exact place is looked for with more care below.)
		if (held_at[cell(q, dsize)] <= 0.0 && depth_at(q) <= closest)
		{
			float low = i == 0 ? 0.0 : (far_off - 1.0) / 1.25, high = far_off;
			[loop] for (int k = 0; k < 6 && high - low > 0.7; k++)
			{
				const float middle = (low + high) * 0.5;
				const float2 m = at + by * middle;
				if (!hand(held_at, m) && depth_at(m) <= closest)
					high = middle;
				else
					low = middle;
			}
			return high;
		}
		far_off = far_off * 1.25 + 1.0;
	}
	return -1.0;
}
static float4 outline = -2.0; // (from the gap each way to where what is behind goes on; -2: not looked for yet)
static const float2 WAYS[4] = {float2(1.0, 0.0), float2(-1.0, 0.0), float2(0.0, 1.0), float2(0.0, -1.0)};
void look_around(float2 at, float closest)
{
	if (outline.x != -2.0)
		return;
	float4 found = -1.0;
	[loop] for (int way = 0; way < 4; way++)
		found = way == int4(0, 1, 2, 3) ? begins(at, WAYS[way] / size, closest) : found;
	outline = found;
}
// What is beside the gap, on the side that is the nearest: is it going its own way?
Goer beside(float2 at, float closest, float4 begin)
{
	Goer one;
	one.went = 0.0;
	one.its = 0.0;
	if (!HAS_MOTION || frames == 0)
		return one;
	float least = 1e9;
	[loop] for (int way = 0; way < 4; way++)
	{
		const float2 by = WAYS[way] / size;
		const float off = begin[way];
		if (off < 0.0 || off > least)
			continue;
		// (A little further in: at an outline the vectors are often those of what is in front.)
		const float2 q = at + by * (off + 8.0);
		if (!inside(q) || hand(held_at, q))
			continue;
		const int2 c = cell(q, dsize);
		const float d = depth[c];
		bool seen;
		const float2 own = moved(c) - (through(q, d, back[0], seen) - q);
		if (!seen || d > closest || (IN_CABIN && metres(d) < CAR_REACH))
			continue;
		least = off;
		const bool goes_itself = length(own * size) > 1.5 && length(own) < 0.25;
		one.went = goes_itself ? own : 0.0;
		one.its = goes_itself ? d : 0.0;
	}
	return one;
}
// A patch from an earlier frame was lit as it was then, and its outline (the gun's own, from a while ago) shows on the
// ground. So it is made as light as what is around the gap is now: by how the two frames differ there, drawn over it.
// `like`: how much of what is around the gap looks the same in both, 0 to 1. If little does, the patch is of something else.
float3 lit_as_now(Texture2D<float4> from, Texture2D<float> its_depth, Texture2D<float> its_held, float4x4 there, float2 at, float closest, float2 went, float4 begin, out float like)
{
	float3 sum = 0.0;
	float weight = 0.0, against_it = 0.0;
	[loop] for (int way = 0; way < 4; way++)
	{
		const float2 by = WAYS[way] / size, side = by.yx;
		const float off = begin[way];
		if (off < 0.0)
			continue;
		[loop] for (int i = 0; i < 3; i++)
		{
			const float2 q = at + by * (off + 6.0 + 7.0 * i) + side * (i * 10.0 - 10.0);
			if (!inside(q) || hand(held_at, q))
				continue;
			bool seen;
			const float d = depth_at(q);
			const float2 was = through(q, IN_CABIN && metres(d) < 2.4 ? clip_z : d, there, seen) + went;
			if (!seen || !inside(was) || d > closest || hand(its_held, was))
				continue;
			const float w = 1.0 / (off + 8.0);
			const float3 by_how_much = scene.SampleLevel(smooth_clamp, q, 0).rgb - from.SampleLevel(smooth_clamp, was, 0).rgb;
			if (any(abs(by_how_much) > 0.12)) // (something else is there, not another light)
			{
				against_it += w;
				continue;
			}
			sum += by_how_much * w;
			weight += w;
		}
	}
	like = weight + against_it > 0.0 ? weight / (weight + against_it) : 1.0;
	return weight > 0.0 ? sum / weight : 0.0;
}
// (The first that agrees with what is around the gap; failing that, the one that agrees the most, if at all.)
bool from_earlier(float2 far_place, float2 to, float closest, float2 at, float around, out float3 colour)
{
	colour = 0.0;
	if (frames == 0)
		return false;
	// (Past the picture's edge there is nothing beside the place to go by.)
	const bool within = inside(far_place);
	Goer goer;
	goer.went = 0.0;
	goer.its = 0.0;
	if (within)
	{
		look_around(at, around);
		goer = beside(at, around, outline);
	}
	float best = -1.0;
#define TRY(n, age, pic, dep, hel) \
	if (frames > n && best < 0.5) \
	{ \
		float2 where = 0.0; \
		bool follow = false, got = false; \
		[loop] for (int turn = goer.its > 0.0 && age < 6.5 ? 0 : 1; turn < 2 && !got; turn++) \
		{ \
			follow = turn == 0; \
			got = earlier_one(pic, dep, hel, back[n], forth[n], far_place, to, closest, age, goer, follow, where); \
		} \
		if (got) \
		{ \
			float like = 1.0; \
			float3 light_of_it = 0.0; \
			if (within) light_of_it = lit_as_now(pic, dep, hel, back[n], at, around, follow ? goer.went * age : 0.0, outline, like); \
			if (like > best) { best = like; colour = saturate(sharp(pic, where) + light_of_it); } \
		} \
	}
	TRY(0, 1.0, scene_1, depth_1, held_1)
	TRY(1, ages.x, scene_2, depth_2, held_2)
	TRY(2, ages.y, scene_3, depth_3, held_3)
	TRY(3, ages.z, scene_4, depth_4, held_4)
	TRY(4, ages.w, scene_5, depth_5, held_5)
	return best > 0.12;
}
// What no frame shows: what is next to it and further off, drawn over it from both sides. (The picture is mirrored there.)
float3 from_beside(float2 at, float closest)
{
	float3 sum = 0.0;
	float weight = 0.0;
	look_around(at, closest);
	[loop] for (int way = 0; way < 4; way++)
	{
		const float2 by = WAYS[way] / size;
		const float high = outline[way];
		if (high < 0.0)
			continue;
		const float w = 1.0 / (high * high + 4.0);
		const float2 there = at + by * (high * 2.0 + 2.0);
		const bool good = inside(there) && !hand(held_at, there) && depth_at(there) <= closest;
		sum += scene.SampleLevel(smooth_clamp, good ? there : at + by * (high + 1.5), 0).rgb * w;
		weight += w;
	}
	return weight > 0.0 ? sum / weight : scene.SampleLevel(smooth_clamp, clamp(at, 0.0, 1.0), 0).rgb;
}
// What a turn shows that was never drawn, a strip along the edge, is not made up: the outer part of the picture is drawn out
// over it, the more the nearer the edge. (So this is where `own` looks in its place.)
// Corners are constant across the display. Write them once from the
// late camera buffer, ahead of MAIN, including on rotation-only pictures.
[numthreads(4, 1, 1)]
void coverage(uint3 id : SV_DispatchThreadID)
{
	const uint i = id.x;
	const bool inside_car = cabin();
	if (i == 0)
	{
		facts[33] = inside_car ? 1 : 0;
		rest_count[0] = 0;
		rest_count[1] = rest_count[2] = 1;
		rest_count[3] = 0;
		gaps_count[0] = gaps_count[3] = 0;
		gaps_count[1] = gaps_count[2] = 1;
	}
	const float2 uv = float2(i & 1, i >> 1);
	bool seen;
	float2 p = through(uv, clip_z, to_aimed, seen) * size;
	facts[17 + 2*i] = asint(seen ? p.x : -1.0e8);
	facts[18 + 2*i] = asint(p.y);
	if (edge_history > 0)
	{
		p = through(uv, clip_z, mul(forth[0], to_aimed), seen) * size;
		facts[25 + 2*i] = asint(seen ? p.x : -1.0e8);
		facts[26 + 2*i] = asint(p.y);
	}
}
// How far in the edge is drawn out, at most: the gaps between lie within the corners'.
[numthreads(1, 1, 1)]
void reach(uint3 id : SV_DispatchThreadID)
{
	float4 most = 0.0;
	[loop] for (int i = 0; i < 4; i++)
	{
		const float2 p = asfloat(int2(facts[17 + 2*i], facts[18 + 2*i]));
		if (p.x <= -1.0e8) { most = size.xyxy; break; }
		if (i & 1) most.z = max(most.z, size.x - p.x); else most.x = max(most.x, p.x);
		if (i >> 1) most.w = max(most.w, size.y - p.y); else most.y = max(most.y, p.y);
	}
	[unroll] for (int k = 0; k < 4; k++)
		facts[34 + k] = DRAW_OUT && most[k] > 0.0 ? int(min(max(most[k] * 2.3, 1.0), 0.4 * size[k & 1])) + 1 : 0;
}
float4 uncovered(float2 own, uint base)
{
	float2 corner[4];
	[unroll] for (int i = 0; i < 4; i++)
		corner[i] = asfloat(int2(facts[base + 2*i], facts[base + 2*i + 1]));
	if (min(min(corner[0].x, corner[1].x), min(corner[2].x, corner[3].x)) <= -1.0e8)
		return size.xyxy;
	const float2 down = saturate((own.yy - float2(corner[0].y, corner[1].y)) / max(float2(corner[2].y - corner[0].y, corner[3].y - corner[1].y), 1.0));
	const float2 along = saturate((own.xx - float2(corner[0].x, corner[2].x)) / max(float2(corner[1].x - corner[0].x, corner[3].x - corner[2].x), 1.0));
	const float left = lerp(corner[0].x, corner[2].x, down.x), right = lerp(corner[1].x, corner[3].x, down.y);
	const float top = lerp(corner[0].y, corner[1].y, along.x), bottom = lerp(corner[2].y, corner[3].y, along.y);
	return float4(left, top, size.x - right, size.y - bottom);
}
float2 pulled(float2 own_uv)
{
	const float2 own = own_uv * size;
	float4 gap = max(uncovered(own, 17), 0.0);
	if (!any(gap > 0) || all(gap == size.xyxy)) return own_uv;
	// A turn back over a recent view needs no stretch. Intersect the
	// uncovered margins, keeping a small overlap for parallax near corners.
	if (edge_history > 0.0 && any(float4(own, size - own) < gap * 2.3))
	{
		const float4 prior = uncovered(own, 25);
		const float4 border = float4(own, size - own);
		const float4 clearance = min(border.yxwz - prior.yxwz, border.wzyx - prior.wzyx);
		const float4 overlap = smoothstep(0.0, 32.0, clearance);
		gap = lerp(gap, clamp(prior + 2.0, 0.0, gap), overlap * edge_history);
	}
	const float4 room = min(max(gap * 2.3, 1.0), 0.4 * size.xyxy), by = min(gap, room * 0.45);
	const float4 near_by = saturate(1.0 - float4(own, size - own) / room);
	const float4 add = by * near_by * near_by;
	return (own + add.xy - add.zw) / size;
}
// A vehicle can leave the new frame while it still covers part of the
// intermediate view. Extend the displacement of its last visible surface
// in 3D, then solve for the corresponding texel of the previous frame.
bool departing(float2 to, out float3 colour)
{
	colour = 0.0;
	const float inset = 0.5 / dsize.x;
	const float2 border = float2(to.x < 0.5 ? inset : 1.0 - inset, to.y);
	const int2 c = cell(border, dsize);
	const float d = depth[c];
	const float2 prev = border + moved(c);
	if (held_at[c] > 0.0 || !inside(prev) || metres(d) > 16.0)
		return false;
	const float old = depth_1[cell(prev, dsize)];
	const float4 now = clip_point(border, d) * metres(d);
	const float4 then = mul(clip_point(prev, old), forth[0]) * metres(old);
	const float4 delta = now - then;
	if (abs(delta.w) > now.w * 0.65 || held_1[cell(prev, dsize)] > 0.0)
		return false;
	const float4 edge = mul(now + delta * ahead, to_aimed);
	const float2 gap = to - screen_point(edge);
	if (edge.w <= 0.0 || gap.x * (border.x - 0.5) < 0.0 || abs(gap.x) > 0.25)
		return false;
	float2 q = prev + gap * edge.w / metres(old);
	const float4 shift = mul(delta * (1.0 + ahead), to_aimed);
	const float4x4 project = mul(forth[0], to_aimed);
	[loop] for (int i = 0; i < 5; i++)
	{
		if (!inside(q))
			return false;
		const int2 at = cell(q, dsize);
		const float z = depth_1[at];
		const float4 target = mul(clip_point(q, z), project) + shift / metres(z);
		const float2 err = to - screen_point(target);
		if (target.w < 0.2 || held_1[at] > 0.0 || abs(metres(z) - metres(old)) > metres(old) * 0.55)
			return false;
		if (length(err * size) < (i == 4 ? 12.0 : 1.5))
		{
			colour = sharp(scene_1, q);
			return true;
		}
		q += err * target.w;
	}
	return false;
}
// Search in the output view, where the road meets the reprojected
// silhouette. A ray at infinity can be hundreds of pixels away from that
// edge during an orbit and would mirror lane markings over the bodywork.
bool beside_body(float2 to, out float3 colour)
{
	uint w, h;
	lands.GetDimensions(w, h);
	const int2 origin = int2(to * float2(w,h));
	float3 sum = 0;
	float weight = 0;
	[loop] for (int i = 0; i < 4; ++i)
	{
		const int2 step = int2(WAYS[i]);
		[loop] for (int r = 1; r <= 128; r += 1 + r / 4)
		{
			const int2 p = origin + step * r;
			if (any(p < 0) || any(p >= int2(w,h))) break;
			const uint entry = lands[p];
			if (entry == NOTHING) continue;
			const float2 q = (float2(entry & 2047, entry >> 11 & 2047) + 0.5) / float2(w,h);
			if (hand(held_at, q)) continue;
			const float2 inward = q + WAYS[i] * min(8.0, 1.0 + r * 0.25) / float2(w,h);
			const float scale = 1.0 / (4.0 + r * r);
			const float2 src = inside(inward) && !hand(held_at, inward) ? inward : q;
			sum += scene.SampleLevel(smooth_clamp, src, 0).rgb * scale;
			weight += scale;
			break;
		}
	}
	colour = sum / max(weight, 1e-8);
	return weight > 0;
}
// A place of the newest frame as the picture has it: what goes its own way is lit as it is between the two frames.
float3 surface(float2 at, float best)
{
	float3 now = sharp(scene, at);
	if (CARRIES && ahead < 0.0 && HAS_MOTION && frames > 0)
	{
		bool seen;
		const float2 prev = at + moved(cell(at, dsize));
		const float2 own = prev - through(at, best, back[0], seen);
		if (seen && inside(prev) && length(own * size) > 2.0 && length(own) < 0.25 && held_1[cell(prev, dsize)] < 0.5)
		{
			const float old = depth_1[cell(prev, dsize)];
			const float z = mul(clip_point(prev, old), forth[0]).w * metres(old) / metres(best);
			if (z > 0.55 && z < 1.65)
				now = lerp(now, scene_1.SampleLevel(smooth_clamp, prev, 0).rgb, saturate(-ahead));
		}
	}
	return now;
}
// (The search through the earlier frames is long, and few places need it: they are left to a pass of their own, `mend`,
// with what was found out about them here.)
static bool unmended = false;
static Gap gap;
float3 world_at(float2 to)
{
	const float2 far_place = far_through(to, to_drawn);
	float2 at = far_place;
	float best = -1.0, closest = 1.0;
	bool behind_gun = false;
	if (!NOT_A_TURN || (edge_history > 0 && !inside(at)))
		best = inside(at) ? depth_at(at) : -1.0;
	else
	{
		uint w, h;
		lands.GetDimensions(w, h);
		const int2 p = int2(to * float2(w, h)), last = int2(w, h) - 1;
		// (Cells with nothing in them, where a surface has grown, have it beside them.)
		static const int2 ways[17] = {int2(0, 0), int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1), int2(1, 1), int2(-1, -1), int2(1, -1), int2(-1, 1),
			int2(0, 3), int2(0, -3), int2(3, 0), int2(-3, 0), int2(3, 3), int2(-3, -3), int2(3, -3), int2(-3, 3)};
		uint had = NOTHING;
		float nearest = 0.0;
		[loop] for (int i = 0; i < 17 && (i < 9 || best < 0.0); i++)
		{
			const uint one = lands[clamp(p + ways[i], 0, last)];
			if (one == NOTHING || (had != NOTHING && abs(int(one >> 22) - int(had >> 22)) <= 2))
				continue;
			had = one;
			const float2 guess = (float2(one & 2047, one >> 11 & 2047) + 0.5) / float2(w, h);
			float near;
			const float2 found = settle_on(to, guess, near, nearest);
			if (near > best)
			{
				best = near;
				at = found;
			}
			else if (near < 0.0 && HOLDS)
				behind_gun = behind_gun || hand(held_at, found) || hand(held_at, guess);
		}
		if (best < 0.0)
		{
			float near;
			const float2 found = settle_on(to, far_place, near, nearest);
			if (near >= 0.0)
			{
				best = near;
				at = found;
			}
			else if (!inside(found))
				closest = 1.0; // (it lies past the frame's edge: the same surface goes on there)
			else if (!(behind_gun = behind_gun || (HOLDS && (hand(held_at, found) || hand(held_at, far_place)))))
				closest = nearest * 0.9 + 1e-6; // (the thing whose outline this is beside is not what is behind it)
		}
	}
	const bool gun = HOLDS && (best < 0.0 && behind_gun || hand(held_at, at));
	if (best >= 0.0 && !gun)
	{
		return surface(at, best);
	}
	const uint2 whole_at = uint2(clamp(at, 0.0, 1.0) * 65535.0 + 0.5);
	gap.at = whole_at.y << 16 | whole_at.x;
	gap.closest = gun ? -1.0 : closest;
	unmended = true;
	return 0.0;
}

float3 filled(float2 to, float2 far_place, float2 at, float closest, bool gun)
{
	float3 colour;
	if (!gun && CARRIES && frames > 0 && ahead < 0.0 && HAS_MOTION && abs(to.x - 0.5) > 0.25 && departing(to, colour))
		return colour;
	const float around = gun ? (FIRST_PERSON && !IN_CABIN ? near_z / 1.2 + clip_z : 1.0) : closest; // (in a car, all that is near and not held is the car's)
	if (from_earlier(far_place, to, gun ? 1.0 : closest, at, around, colour))
		return colour;
	if (CARRIES && gun && beside_body(to, colour))
		return colour;
	return from_beside(at, around);
}

// --- The HUD ------------------------------------------------------------------
// The minimap and the figures stay where they are on the screen; quest markers, names and loot labels stand in the world
)HLSL" R"HLSL(// and go with it; and the markers of what is out of sight are held at the screen's edge. All are in one layer. What of it
// stays is remembered by its place. All else is taken in whole pieces (a marker and the distance under it are one), and
// for each piece it is decided once: it goes the way it was seen to go since the frame before.
static const int PARTS = 1024, EACH = 48;
int2 cells4() { return int2(size) / 4; }
int2 cells8() { return int2(size) / 8; }
[numthreads(8, 8, 1)]
void shrink(uint3 id : SV_DispatchThreadID)
{
	if (any(int2(id.xy) >= cells4()))
		return;
	const float2 at = float2(id.xy) * 4.0 + 1.0;
	float sum = 0.0;
	[unroll] for (int i = 0; i < 4; i++)
		sum += layer.SampleLevel(smooth_clamp, (at + float2(i & 1, i >> 1) * 2.0) / size, 0).a;
	cover_to[id.xy] = sum * 0.25;
}
float was_at(int2 q) { return all(q >= 0) && all(q < cells4()) ? cover_was[q] : 0.0; }
float2 hud_shift(float2 uv) { return (far_through(uv, hud_before) - uv) * size * 0.25; } // (in cells of 4)
[numthreads(8, 8, 1)]
void remember(uint3 id : SV_DispatchThreadID)
{
	const int2 q = int2(id.xy);
	if (any(q >= cells4()))
		return;
	const float now = cover[q];
	float2 kept = HUD_BEFORE ? known[q] : 0.0;
	const float2 shift = HUD_BEFORE ? hud_shift((float2(q) + 0.5) / float2(cells4())) : 0.0;
	if (dot(shift, shift) > 6.0)
	{
		// (It sways by a little.)
		float same = 1.0;
		[unroll] for (int i = 0; i < 5; i++)
			same = min(same, abs(now - was_at(q + int2(i == 1 ? 1 : i == 2 ? -1 : 0, i == 3 ? 1 : i == 4 ? -1 : 0))));
		const bool as_kept = abs(now - kept.x) < 0.1;
		if (now > 0.03 && same < 0.05)
		{
			// (What is even shows no motion: told by its border, as `decide` does it, and slowly here.)
			if (as_kept || kept.y < 0.3)
				kept = float2(kept.y < 0.3 ? now : lerp(kept.x, now, 0.25), min(kept.y + 0.17, 1.0));
		}
		else if (now < kept.x - 0.1)
			kept.y = max(kept.y - 0.34, 0.0);
		else if (!as_kept && kept.y < 0.5)
			kept.y = max(kept.y - 0.2, 0.0);
	}
	else if (now < kept.x - 0.1)
		kept.y = max(kept.y - 0.15, 0.0);
	known_to[q] = kept;
}
bool stays_here(int2 q) // is all there is in this cell of 4 what is remembered to stay?
{
	const float now = cover[q];
	[unroll] for (int i = 0; i < 5; i++)
	{
		const int2 p = clamp(q + int2(i == 1 ? 1 : i == 2 ? -1 : 0, i == 3 ? 1 : i == 4 ? -1 : 0), 0, cells4() - 1);
		const float2 one = known[p];
		if (one.y >= 0.5 && abs(one.x - now) < (i == 0 ? 0.12 : 0.06))
			return true;
	}
	return false;
}
uint at8(int2 c) { return uint(c.y * cells8().x + c.x); }
[numthreads(8, 8, 1)]
void label(uint3 id : SV_DispatchThreadID)
{
	const int2 c = int2(id.xy);
	if (any(c >= cells8()))
		return;
	bool loose = false;
	[unroll] for (int i = 0; i < 4; i++)
	{
		const int2 q = min(c * 2 + int2(i & 1, i >> 1), cells4() - 1);
		loose = loose || (cover[q] > 0.06 && !stays_here(q));
	}
	labels[at8(c)] = loose ? at8(c) + 1 : 0;
}
// Every cell of a piece takes the highest number in it: from those near by, and from the one its own names.
[numthreads(8, 8, 1)]
void join(uint3 id : SV_DispatchThreadID)
{
	const int2 c = int2(id.xy), all_of = cells8();
	if (any(c >= all_of))
		return;
	const uint mine = labels[at8(c)];
	if (mine == 0)
		return;
	uint most = max(mine, labels[mine - 1]);
	[loop] for (int y = -5; y <= 5; y++)
		[loop] for (int x = -3; x <= 3; x++)
		{
			const int2 q = c + int2(x, y);
			if (all(q >= 0) && all(q < all_of))
				most = max(most, labels[at8(q)]);
		}
	if (most > mine)
	{
		InterlockedMax(labels[at8(c)], most);
		InterlockedMax(labels[mine - 1], most);
	}
}
// parts, EACH to a piece: 0 its ink, 1..9 how unlike it is to what was there (at nine places a cell apart), 10..34 to what was
// where the turn would have it from (twenty-five), 35 cells, 36 and 37 the sum of their places, 38 those that went before,
// 39 those that were there before and stayed, 40..43 how far it reaches, 44 the answer (1 goes). At the end: how many there are.
[numthreads(64, 1, 1)]
void clear_parts(uint3 id : SV_DispatchThreadID)
{
	const uint field = id.x % EACH;
	if (id.x <= uint(PARTS * EACH))
		parts[id.x] = id.x < uint(PARTS * EACH) && (field == 40 || field == 42) ? 0xFFFF : 0;
}
[numthreads(8, 8, 1)]
void number_parts(uint3 id : SV_DispatchThreadID) // (the first of each piece gets it a number: in the top half of its label)
{
	const int2 c = int2(id.xy);
	if (any(c >= cells8()))
		return;
	const uint i = at8(c);
	if (labels[i] == i + 1)
	{
		uint n;
		InterlockedAdd(parts[PARTS * EACH], 1, n);
		labels[cells8().x * cells8().y + i] = min(n, uint(PARTS - 1));
	}
}
uint part_of(int2 c) { const uint l = labels[at8(c)]; return l == 0 ? 0xFFFFFFFF : labels[cells8().x * cells8().y + l - 1]; }
[numthreads(8, 8, 1)]
void compare(uint3 id : SV_DispatchThreadID)
{
	const int2 c = int2(id.xy);
	if (any(c >= cells8()))
		return;
	const uint part = part_of(c);
	if (part == 0xFFFFFFFF)
		return;
	const uint base = part * EACH;
	const float2 uv = (float2(c) + 0.5) / float2(cells8());
	const int2 shift = HUD_BEFORE ? int2(round(hud_shift(uv))) : 0;
	InterlockedAdd(parts[base + 35], 1);
	InterlockedAdd(parts[base + 36], c.x);
	InterlockedAdd(parts[base + 37], c.y);
	InterlockedMin(parts[base + 40], c.x);
	InterlockedMax(parts[base + 41], c.x);
	InterlockedMin(parts[base + 42], c.y);
	InterlockedMax(parts[base + 43], c.y);
	if (!HUD_BEFORE)
		return;
	const int2 from = c + int2(round(float2(shift) * 0.5));
	if (all(from >= 0) && all(from < cells8()) && goes_was[from] > 0.7)
		InterlockedAdd(parts[base + 38], 1);
	const float here_was = goes_was[c];
	if (here_was > 0.2 && here_was < 0.4)
		InterlockedAdd(parts[base + 39], 1);
	[loop] for (int i = 0; i < 4; i++)
	{
		const int2 q = c * 2 + int2(i & 1, i >> 1);
		const float now = cover[min(q, cells4() - 1)];
		InterlockedAdd(parts[base], uint(now * 255.0));
		[loop] for (int k = 0; k < 9; k++)
			InterlockedAdd(parts[base + 1 + k], uint(abs(now - was_at(q + int2(k % 3, k / 3) - 1)) * 255.0));
		[loop] for (int j = 0; j < 25; j++)
			InterlockedAdd(parts[base + 10 + j], uint(abs(now - was_at(q + shift + int2(j % 5, j / 5) - 2)) * 255.0));
	}
}
[numthreads(64, 1, 1)]
void decide(uint3 id : SV_DispatchThreadID)
{
	if (id.x >= uint(PARTS))
		return;
	const uint base = id.x * EACH, count = parts[base + 35];
	if (count == 0)
		return;
	const float2 whole = float2(cells8()), middle = float2(parts[base + 36], parts[base + 37]) / float(count) + 0.5, uv = middle / whole;
	const float2 wide = float2(parts[base + 41] - parts[base + 40], parts[base + 43] - parts[base + 42]) + 1.0;
	const float ink = float(parts[base]) + 1.0;
	uint least_s = 0xFFFFFFFF, least_g = 0xFFFFFFFF, i;
	[loop] for (i = 0; i < 9; i++)
		least_s = min(least_s, parts[base + 1 + i]);
	[loop] for (i = 0; i < 25; i++)
		least_g = min(least_g, parts[base + 10 + i]);
	const float2 shift = HUD_BEFORE ? hud_shift(uv) : 0.0;
	const float stay = float(least_s) / ink, go = float(least_g) / ink, went = float(parts[base + 38]) / float(count), stayed = float(parts[base + 39]) / float(count);
	const bool small = wide.x < whole.x * 0.09 && wide.y < whole.y * 0.14;
	float answer;
	const float seen_to_stay = prior[int2(middle / 4.0)];
	// (Markers of what is out of sight: at the very edge, sliding along it.)
	if (small && (uv.x < 0.034 || uv.x > 0.966 || uv.y < 0.05 || uv.y > 0.95))
		answer = 0.0;
	else if (HUD_BEFORE && dot(shift, shift) > 6.0 && min(stay, go) < 0.5 && (go < stay * 0.7 || stay < go * 0.7))
		answer = go < stay ? 1.0 : 0.0;
	else if (went > 0.3 || stayed > 0.3)
		answer = went > stayed ? 1.0 : 0.0;
	else
		answer = small || seen_to_stay < 0.3 ? (seen_to_stay > 0.6 ? 0.0 : 1.0) : 0.0;
	parts[base + 44] = answer > 0.5 ? 1 : 0;
}
// 1 goes; 0.3 stays, a piece of its own; 0.1 stays, remembered; 0 nothing here, and what there is of glow goes nowhere.
[numthreads(8, 8, 1)]
void tell(uint3 id : SV_DispatchThreadID)
{
	const int2 c = int2(id.xy), all_of = cells8();
	if (any(c >= all_of))
		return;
	const uint part = part_of(c);
	float is = 0.0;
	if (part != 0xFFFFFFFF)
		is = parts[part * EACH + 44] == 1 ? 1.0 : 0.3;
	else
	{
		float ink = 0.0;
		[unroll] for (int i = 0; i < 4; i++)
			ink = max(ink, cover[min(c * 2 + int2(i & 1, i >> 1), cells4() - 1)]);
		if (ink > 0.06)
			is = 0.1;
		else
		{
			// (A thin border of cover and the glow around a marker go with it.)
			[loop] for (int r = 1; r <= 3 && is == 0.0; r++)
				[loop] for (int k = 0; k < 8; k++)
				{
					static const int2 ways[8] = {int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1), int2(1, 1), int2(-1, -1), int2(1, -1), int2(-1, 1)};
					const int2 q = c + ways[k] * r;
					if (any(q < 0) || any(q >= all_of))
						continue;
					const uint its = part_of(q);
					if (its != 0xFFFFFFFF && parts[its * EACH + 44] == 1)
					{
						is = 1.0;
						break;
					}
				}
		}
	}
	goes_to[c] = is;
	if (all((c & 3) == 1))
	{
		const float was = prior[c / 4];
		const float2 shift = HUD_BEFORE ? hud_shift((float2(c) + 0.5) / float2(all_of)) : 0.0;
		if (dot(shift, shift) > 6.0)
			prior[c / 4] = saturate(is > 0.05 && is < 0.5 ? was + 0.03 : is > 0.5 ? was - 0.02 : was);
	}
}
)HLSL" R"HLSL(// The game lays its HUD on in linear light. Taken for a plain mix, 3 to 8 parts in a hundred of a bright sign under it were
// left behind as "the HUD's", and stood there as a ghost while the sign went on. (`look` keeps its light as it is shown.)
float3 light(float3 c) { return LINEAR_HUD ? (c <= 0.04045 ? c / 12.92 : pow(max((c + 0.055) / 1.055, 0.0), 2.4)) : c; }
float3 shown(float3 l) { return LINEAR_HUD ? (l <= 0.0031308 ? l * 12.92 : 1.055 * pow(max(l, 1e-6), 1.0 / 2.4) - 0.055) : l; }
// What stays, kept as it looks while nothing is over it.
[numthreads(8, 8, 1)]
void keep(uint3 id : SV_DispatchThreadID)
{
	if (any(id.xy >= uint2(size)))
		return;
	const int2 q = min(int2(id.xy) / 4, cells4() - 1);
	const float2 one = known[q];
	if (one.y < 0.5 || abs(one.x - cover[q]) > 0.04 || goes[min(q / 2, cells8() - 1)] > 0.2)
		return;
	const float4 with = layer[id.xy];
	look_to[id.xy] = float4(saturate(shown(max(light(with.rgb) - (1.0 - with.a) * light(scene[id.xy].rgb), 0.0))), with.a);
}
// The HUD at a place by itself: its own colour, times its cover, and its cover.
float4 hud_at(float2 uv)
{
	const float4 with = layer.SampleLevel(smooth_clamp, uv, 0);
	return float4(max(light(with.rgb) - (1.0 - with.a) * light(scene.SampleLevel(smooth_clamp, uv, 0).rgb), 0.0), with.a);
}
bool kept_at(float2 uv) { return known[min(int2(uv * size) / 4, cells4() - 1)].y >= 0.5; }
float3 with_hud(float3 o, float2 own, float2 far_place)
{
	const float2 there = far_through(far_place, to_hud);
	const float3 bare = o;
	bool any_hud = false;
	o = light(o);
	if (inside(there) && goes[cell(there, float2(cells8()))] > 0.7)
	{
		float4 one = hud_at(there);
		if (kept_at(there))
		{
			// (What stays is under it, and is not taken along.)
			float4 under = look.SampleLevel(smooth_clamp, there, 0);
			under.rgb = light(under.rgb);
			const float a = saturate(1.0 - (1.0 - one.a) / max(1.0 - under.a, 0.02));
			one = float4(max(one.rgb - (1.0 - a) * under.rgb, 0.0), a);
			if (a < 0.06)
				one = 0.0;
		}
		o = o * (1.0 - one.a) + one.rgb;
		any_hud = true;
	}
	if (goes[cell(own, float2(cells8()))] > 0.7)
	{
		if (kept_at(own))
		{
			const float4 under = look[cell(own, size)];
			o = o * (1.0 - under.a) + light(under.rgb);
			any_hud = true;
		}
	}
	else
	{
		const int2 p = cell(own, size);
		const float4 with = layer[p];
		const float3 its = light(with.rgb) - (1.0 - with.a) * light(scene[p].rgb);
		// (Where it covers nothing and adds nothing, rounding is all there is.)
		if (with.a > 0.0 || any(abs(with.rgb - scene[p].rgb) > 0.006))
		{
			o = max(o * (1.0 - with.a) + its, 0.0);
			any_hud = true;
		}
	}
	return any_hud ? shown(o) : bare;
}

bool sways() { return HOLDS && HAS_MOTION && (CARRIES || ahead != 0.0) && frames > 0 && (CARRIES || facts[6] > 20); }
float3 whole(uint2 id)
{
	const float2 own = (float2(id.xy) + 0.5) / size;
	const float2 to = DRAW_OUT ? pulled(own) : own;
	float3 o = scene[id].rgb;
	float held = HOLDS ? smoothstep(0.2, 0.6, held_at.SampleLevel(smooth_clamp, own, 0)) : 0.0;
	if (sways())
	{
		// What is held sways. Where it goes next can only be guessed, and a wrong guess is taken back in the next frame: the
		// barrel twitched. So it is shown on its way between the two places it is known to have been at.
		// (Each place of it goes its own way, the barrel's end another than the grip. Looked for from the whole gun's mean way, what
		// is thin there, the bead and the rings, was missed, and flickered: so each is sent to where it comes to lie.)
		float most = -1.0;
		float2 from = own;
		uint w, h;
		held_lands.GetDimensions(w, h);
		const int2 p = int2(own * float2(w, h)), last = int2(w, h) - 1;
		static const int2 about[13] = {int2(0, 0), int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1), int2(1, 1), int2(-1, -1), int2(1, -1), int2(-1, 1),
			int2(0, 2), int2(0, -2), int2(2, 0), int2(-2, 0)};
		uint had = NOTHING;
		const int probes = facts[TILES + (uint(p.x) >> 4) + (uint(p.y) >> 4) * ((w + 15) >> 4)] ? 13 : 0;
		[loop] for (int k = 0; k < probes && most < 1.0; k++)
		{
			const uint one = held_lands[clamp(p + about[k], 0, last)];
			if (one == NOTHING || one == had)
				continue;
			had = one;
			float2 q = (float2(one & 2047, one >> 11 & 2047) + 0.5) / float2(w, h);
			float2 by = held_step(cell(q, dsize));
			if (CARRIES)
			{
				[loop] for (int i = 0; i < 3; ++i)
				{
					const int2 c = cell(q, dsize);
					if (held_at[c] <= 0.0)
						break;
					const float2 err = own - body_at(q, depth[c], carried_by[c].xy);
					q += err;
					if (length(err * size) < 0.3) break;
				}
				if (!inside(q)) continue;
			}
			else
			{
				[loop] for (int i = 0; i < 2; i++)
				{
					const int2 c = cell(own + by, dsize);
					if (held_at[c] <= 0.0) break;
					by = held_step(c);
				}
				q = own + by;
			}
			const float is = smoothstep(0.2, 0.6, held_at.SampleLevel(smooth_clamp, q, 0));
			if (is > most)
			{
				most = is;
				from = q;
			}
		}
		if (most < 0.0 && FIRST_PERSON)
		{
			// (It goes on past the picture's edge: there its last row is drawn out.)
			const float2 q = own + float2(facts[2], facts[3]) / float(facts[6]) / 16.0 / dsize * ahead, on = clamp(q, 0.5 / size, 1.0 - 0.5 / size);
			if (any(q != on))
			{
				from = on;
				most = smoothstep(0.2, 0.6, held_at.SampleLevel(smooth_clamp, on, 0));
			}
		}
		held = max(most, 0.0);
		if (held > 0.0)
		{
			// Match the lighting as well as the pose. Exclude glass (0.8):
			// the background visible through it has a different motion.
			// Specular trim on the body is already sharpened in the source.
			// A positive filter cannot add a second bright rim.
			o = CARRIES ? scene.SampleLevel(smooth_clamp, from, 0).rgb : sharp(scene, from);
			const float2 prev = from + carried_by[cell(from, dsize)].xy;
			if (ahead < 0.0 && inside(prev) && held_1[cell(prev, dsize)] > 0.9 && held_at[cell(from, dsize)] > 0.9)
			{
				// Lighting may change over the whole surface. Reject a second
				// contour when the old and new high-frequency detail disagree.
				const float3 old = scene_1.SampleLevel(smooth_clamp, prev, 0).rgb;
				const float2 px = 1.5 / size;
				const float3 low = (scene.SampleLevel(smooth_clamp, from + px, 0).rgb +
					scene.SampleLevel(smooth_clamp, from - px, 0).rgb +
					scene.SampleLevel(smooth_clamp, from + float2(px.x, -px.y), 0).rgb +
					scene.SampleLevel(smooth_clamp, from + float2(-px.x, px.y), 0).rgb) * 0.25;
				const float3 prior = (scene_1.SampleLevel(smooth_clamp, prev + px, 0).rgb +
					scene_1.SampleLevel(smooth_clamp, prev - px, 0).rgb +
					scene_1.SampleLevel(smooth_clamp, prev + float2(px.x, -px.y), 0).rgb +
					scene_1.SampleLevel(smooth_clamp, prev + float2(-px.x, px.y), 0).rgb) * 0.25;
				const float disagreement = length((o - low) - (old - prior));
				// Keep changes in illumination, but do not carry an isolated
				// highlight onto a darker surface beside it.
				float trust = 1.0 - smoothstep(0.055, 0.20, disagreement);
				if (CARRIES)
				{
					const float peak = dot(old - prior, float3(0.25, 0.5, 0.25));
					trust *= 1.0 - smoothstep(0.08, 0.25, min(peak, dot(old - o, float3(0.25, 0.5, 0.25))));
				}
				o = lerp(o, old, saturate(-ahead) * trust);
			}
		}
	}
	if (held < 1.0)
	{
		const float3 world = world_at(to);
		if (unmended)
		{
			const uint4 over = uint4(saturate(float4(o, held)) * 255.0 + 0.5);
			gap.over = over.a << 24 | over.b << 16 | over.g << 8 | over.r;
			return 0.0;
		}
		o = lerp(world, o, held);
	}
	if (HAS_HUD)
		o = with_hud(o, own, far_through(to, to_drawn));
	return saturate(o);
}
// Nearly all of a picture is world that only needs looking up in the newest frame. That is done by a shader small enough to
// be run many at once; it leaves what needs a search, an earlier frame or the gun to `thorough`. (Both give the same there.)
bool quick(uint2 id, out float3 o)
{
	const float2 own = (float2(id) + 0.5) / size;
	o = 0.0;
	float held = 0.0;
	if (sways())
	{
		uint w, h;
		held_lands.GetDimensions(w, h);
		const int2 p = int2(own * float2(w, h));
		if (facts[TILES + (uint(p.x) >> 4) + (uint(p.y) >> 4) * ((w + 15) >> 4)])
			return false;
		if (FIRST_PERSON)
		{
			const float2 q = own + float2(facts[2], facts[3]) / float(facts[6]) / 16.0 / dsize * ahead;
			if (any(q != clamp(q, 0.5 / size, 1.0 - 0.5 / size)))
				return false;
		}
	}
	else if (HOLDS)
		held = smoothstep(0.2, 0.6, held_at.SampleLevel(smooth_clamp, own, 0));
	if (held > 0.0 && held < 1.0)
		return false;
	const int4 edge = int4(int2(id), int2(size) - 1 - int2(id)), drawn = int4(facts[34], facts[35], facts[36], facts[37]);
	const float2 to = any(edge < drawn) ? pulled(own) : own;
	const float2 far_place = far_through(to, to_drawn);
	if (held >= 1.0)
		o = scene[id].rgb;
	else
	{
		if (!inside(far_place))
			return false;
		float2 at = far_place;
		float depth_here = clip_z;
		if (NOT_A_TURN)
		{
			uint w, h;
			lands.GetDimensions(w, h);
			const int2 p = int2(to * float2(w, h)), last = int2(w, h) - 1;
			// (The nearest thing beside this place; if that comes to lie here, nothing can be in front of it. If not, this is
			// beside its outline, and the others have to be tried.)
			uint first = NOTHING;
			[loop] for (int y = -1; y <= 1; y++)
				[loop] for (int x = -1; x <= 1; x++)
					first = max(first, lands[clamp(p + int2(x, y), 0, last)]);
			if (first == NOTHING)
				return false;
			const uint middle = lands[clamp(p, 0, last)];
			if (middle != NOTHING && (first >> 22) - (middle >> 22) <= 1)
				first = middle;
			float near, nearest = 0.0;
			at = settle_on(to, (float2(first & 2047, first >> 11 & 2047) + 0.5) / float2(w, h), near, nearest);
			if (near >= 0.0 && clamp(log2(max(near, 1e-6)) * 48.0 + 1000.0, 1.0, 1023.0) < float(first >> 22) - 1.0)
				return false;
			if (near < 0.0)
				return false;
			depth_here = near;
		}
		if (HOLDS && hand(held_at, at))
			return false;
		o = surface(at, depth_here);
	}
	if (HAS_HUD)
	{
		const float2 there = far_through(far_place, to_hud);
		const bool goes_here = goes[cell(own, float2(cells8()))] > 0.7;
		float4 its = 0.0;
		if (inside(there) && goes[cell(there, float2(cells8()))] > 0.7)
		{
			if (kept_at(there))
				return false;
			its = hud_at(there);
		}
		const float4 with = layer[id];
		const float3 bare = scene[id].rgb;
		const bool stays = !goes_here && (with.a > 0.0 || any(abs(with.rgb - bare) > 0.006));
		if (goes_here && kept_at(own))
			return false;
		if (stays || any(its > 0.0))
		{
			o = light(o) * (1.0 - its.a) + its.rgb;
			if (stays)
				o = max(o * (1.0 - with.a) + light(with.rgb) - (1.0 - with.a) * light(bare), 0.0);
			o = shown(o);
		}
	}
	o = saturate(o);
	return true;
}
groupshared uint left[64];
groupshared uint left_count, left_from;
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint at : SV_GroupIndex)
{
	if (at == 0)
		left_count = 0;
	GroupMemoryBarrierWithGroupSync();
	if (all(id.xy < uint2(size)))
	{
		float3 o;
		if (quick(id.xy, o))
			result[id.xy] = float4(o, 1.0);
		else
		{
			uint n;
			InterlockedAdd(left_count, 1, n);
			left[n] = id.y << 16 | id.x;
		}
	}
	GroupMemoryBarrierWithGroupSync();
	if (at == 0 && left_count > 0)
	{
		InterlockedAdd(rest_count[3], left_count, left_from);
		InterlockedMax(rest_count[0], (left_from + left_count + 63) / 64);
	}
	GroupMemoryBarrierWithGroupSync();
	if (at < left_count)
		rest[left_from + at] = left[at];
}
[numthreads(64, 1, 1)]
void thorough(uint3 id : SV_DispatchThreadID)
{
	if (id.x >= rest_told[3])
		return;
	const uint one = rest[id.x];
	const uint2 p = uint2(one & 65535, one >> 16);
	const float3 o = whole(p);
	if (!unmended)
	{
		result[p] = float4(o, 1.0);
		return;
	}
	uint n;
	InterlockedAdd(gaps_count[3], 1, n);
	uint room, stride;
	gaps.GetDimensions(room, stride);
	if (n >= room)
	{
		// (More than there is room for: never seen, but the place must not be left as it was.)
		result[p] = float4(scene[p].rgb, 1.0);
		return;
	}
	gap.place = one;
	gaps[n] = gap;
	if ((n & 63) == 0)
		InterlockedMax(gaps_count[0], n / 64 + 1);
}
[numthreads(64, 1, 1)]
void mend(uint3 id : SV_DispatchThreadID)
{
	uint room, stride;
	gaps_told.GetDimensions(room, stride);
	if (id.x >= min(rest_told[3], room))
		return;
	const Gap one = gaps_told[id.x];
	const uint2 p = uint2(one.place & 65535, one.place >> 16);
	const float2 own = (float2(p) + 0.5) / size;
	const float2 to = DRAW_OUT ? pulled(own) : own, far_place = far_through(to, to_drawn);
	const float4 over = float4(one.over & 255, one.over >> 8 & 255, one.over >> 16 & 255, one.over >> 24) / 255.0;
	const bool gun = one.closest < 0.0;
	float3 o = lerp(filled(to, far_place, float2(one.at & 65535, one.at >> 16) / 65535.0, gun ? 1.0 : one.closest, gun), over.rgb, over.a);
	if (HAS_HUD)
		o = with_hud(o, own, far_place);
	result[p] = float4(saturate(o), 1.0);
}
)HLSL";
