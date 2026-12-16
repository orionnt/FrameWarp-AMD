// The mask of what the camera holds (see MASK_SOURCE's comment in framewarp.cpp), with its holes filled.
// Glass leaves no depth: what is seen through a sight is as far away as the world behind it, and the reticle drawn on
// the glass would be moved with the world while the sight's frame stays. So a pixel is held as well where what the
// camera holds is found on all four sides of it, or near by on its left, its right and below (a sight open at the top).
#pragma once
static const char MASK_SOURCE[] = R"HLSL(
Texture2D<float> depth : register(t0);
// What was seen to stay where it is while the world turned (see LEARN_SOURCE and CLOSE_SOURCE); none: 0 wide.
Texture2D<float> closed : register(t1);
RWTexture2D<float> mask : register(u0);
cbuffer how : register(b0) { float nearest; float inverted; };
static int2 cells = int2(0, 0), whole = int2(1, 1);
static const int STEPS = 24;
bool solid(int2 p)
{
	float d = depth[p];
	return inverted > 0.5 ? d > nearest : d < nearest;
}
// (See CLOSE_SOURCE: a cell that is seen to stay along with others around it; one with a sight's edge on either side.)
bool seen_to_stay(int2 p)
{
	return cells.x > 0 && closed[p * cells / whole] % 0.5 > 0.1;
}
bool in_sight(int2 p)
{
	return cells.x > 0 && closed[p * cells / whole] > 0.45;
}
// How many steps away the nearest held pixel is that way (more than STEPS: none).
int look(int2 p, int2 way, int2 size)
{
	[loop] for (int i = 1; i <= STEPS; i++)
	{
		int2 q = p + way * i;
		if (any(q < 0) || any(q >= size))
			break;
		if (solid(q))
			return i;
	}
	return STEPS + 1;
}
// Glass that stands up out of its mount, while aiming: nothing beside it or above it, but under it the wide gap between
// the mount's two posts. It is as wide as the posts' outer sides and stands over them by RISE of the gap (measured on a
// recording of play). Only around the middle of the screen, where a sight is when it is aimed with.
static const int REACH = 18;
static const float RISE = 0.57;
// The first held pixel from q that way, to the pixel; -1: none in reach.
int edge_from(int2 q, int way, int one, int2 size)
{
	[loop] for (int i = 1; i <= REACH; i++)
	{
		int x = q.x + way * i * one;
		if (x < 0 || x >= size.x)
			return -1;
		if (solid(int2(x, q.y)))
		{
			[loop] for (int k = 1; k < one && solid(int2(x - way, q.y)); k++)
				x -= way;
			return x;
		}
	}
	return -1;
}
bool over_gap(int2 p, int top, int gap, int one)
{
	return gap >= 7 * one && gap <= REACH * one && float(top - p.y) <= RISE * float(gap);
}
bool above_mount(int2 p, int2 size, int one)
{
	if (abs(p.x * 2 - size.x) > size.x * 24 / 100 || abs(p.y * 2 - size.y) > size.y * 30 / 100)
		return false;
	[loop] for (int dy = 0; dy <= 12; dy++)
	{
		int2 q = p + int2(0, dy * one);
		if (q.y + one >= size.y)
			return false;
		if (solid(q))
		{
			// Over a post: where it begins, and from a little under that, across the gap, the other one.
			int top = q.y;
			[loop] for (int k = 1; k < one && solid(int2(p.x, top - 1)); k++)
				top--;
			int2 in_post = int2(p.x, top + one);
			[loop] for (int way = -1; way <= 1; way += 2)
			{
				int inner = p.x;
				[loop] for (int i = 0; i < 6 * one && solid(int2(inner, in_post.y)); i++)
					inner += way;
				if (solid(int2(inner, in_post.y)))
					continue;
				int other = edge_from(int2(inner, in_post.y), way, one, size);
				if (other >= 0 && over_gap(p, top, abs(other - inner), one))
					return true;
			}
			return false;
		}
		int left = edge_from(q, -1, one, size);
		if (left < 0)
			continue;
		int right = edge_from(q, 1, one, size);
		if (right < 0)
			continue;
		int top = q.y;
		[loop] for (int k = 1; k < one && solid(int2(left, top - 1)) && solid(int2(right, top - 1)); k++)
			top--;
		return over_gap(p, top, right - left - 1, one);
	}
	return false;
}
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	uint w, h;
	depth.GetDimensions(w, h);
	int2 size = int2(w, h), p = int2(id.xy);
	if (any(p >= size))
		return;
	closed.GetDimensions(w, h);
	cells = int2(w, h);
	whole = size;
	w = size.x;
	bool held = solid(p);
	const bool itself = held;
	if (!held)
	{
		int one = max(int(w) / 240, 1);
		int below = look(p, int2(0, one), size);
		// (A sight's rim, its reticle: over the gun, and seen to stay.)
		if (seen_to_stay(p))
			[loop] for (int i = 1; i <= STEPS && !held; i++)
				held = p.y + i * one < size.y && solid(p + int2(0, i * one));
		if (!held && cells.x > 0 && below <= STEPS && abs(p.x * 2 - size.x) < size.x * 6 / 10)
			held = in_sight(p);
		if (!held && below <= STEPS)
		{
			int left = look(p, int2(-one, 0), size);
			int right = left <= STEPS ? look(p, int2(one, 0), size) : STEPS + 1;
			if (right <= STEPS)
				held = max(below, max(left, right)) <= STEPS / 3 || look(p, int2(0, -one), size) <= STEPS;
		}
	}
	if (!held)
		held = above_mount(p, size, max(int(w) / 240, 1));
	// (Glass: held too, but told apart from what is there itself.)
	mask[p] = itself ? 1.0 : held ? 0.85 : 0.0;
}
)HLSL";

// Of the cells that were seen to stay, once for all pixels, in two runs. The first: which are part of something (0.25),
// and which lie on an upright edge that stands on the gun (0.5 more; 1 more: the gun itself). The second, from that: which
// places have such an edge to their left and to their right (0.5). (In one run the second search waited for the first at
// every step, and took 6 ms of the card.)
static const char CLOSE_SOURCE[] = R"HLSL(
Texture2D<float> depth : register(t0);
Texture2D<float> learned : register(t1); // (the second run: what the first wrote)
RWTexture2D<float> closed : register(u0);
cbuffer how : register(b0) { float nearest; float inverted; float second; float unused; };
static int2 cells = int2(0, 0), whole = int2(1, 1);
bool solid(int2 p)
{
	float d = depth[p];
	return inverted > 0.5 ? d > nearest : d < nearest;
}
bool stays_at(int2 cell)
{
	return all(cell >= 0) && all(cell < cells) && learned[cell] > 0.5;
}
bool solid_at(int2 cell)
{
	return solid(clamp((cell * whole + whole / 2) / max(cells, 1), int2(0, 0), whole - 1));
}
// (One cell by itself is chance: stripes on the road look alike a stripe further on. A rim or a reticle is several.)
bool seen_to_stay(int2 at)
{
	if (!stays_at(at))
		return false;
	int beside = 0;
	[unroll] for (int i = 0; i < 9; i++)
		beside += i != 4 && stays_at(at + int2(i % 3, i / 3) - 1) ? 1 : 0;
	return beside >= 2;
}
// Is this cell of one upright edge that stands on the gun? Followed down to it, and up, from one row to the next (a cell
// few may be missing, where the world behind has the edge's own colour); one that is not five cells long is none.
bool upright(int2 at)
{
	int tall = 1, span = 1;
	[loop] for (int way = 1; way >= -1; way -= 2)
	{
		int2 q = at;
		int missing = 0;
		bool on_gun = false;
		[loop] for (int i = 0; i < 64; i++)
		{
			q.y += way;
			if (q.y < 0 || q.y >= cells.y)
				break;
			if (way > 0 && solid_at(q))
			{
				on_gun = true;
				break;
			}
			span++;
			const int aside = stays_at(q) ? 0 : stays_at(q + int2(1, 0)) ? 1 : stays_at(q - int2(1, 0)) ? -1 : 2;
			if (aside != 2)
			{
				q.x += aside;
				tall++;
				missing = 0;
			}
			else if (++missing > 3)
			{
				span -= missing;
				break;
			}
		}
		if (way > 0 && !on_gun)
			return false;
	}
	return tall >= 5 && tall * 2 >= span;
}
// The upright edges of a sight, on that side: within 64 cells. (A turn to the side does not tell of the edges that lie
// along it, the top one: two sides and the gun below close the glass in.)
// (The gun itself is no rim: the world beside a gun without glass was held with it, in rows, wherever something out in
// the world was taken for the other side.)
bool rim(int2 at, int way)
{
	[loop] for (int i = 1; i <= 64; i++)
	{
		int2 q = at + int2(way * i, 0);
		if (q.x < 0 || q.x >= cells.x)
			return false;
		const float its = learned[q];
		if (its > 0.45)
			return its < 0.9;
	}
	return false;
}
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	uint w, h;
	depth.GetDimensions(w, h);
	whole = int2(w, h);
	learned.GetDimensions(w, h);
	cells = int2(w, h);
	const int2 at = int2(id.xy);
	if (any(at >= cells))
		return;
	// (Where a sight is when it is aimed with, as in LEARN_SOURCE; its own cells reach a little further.)
	const bool middle = abs(at.x * 2 - cells.x) < cells.x * 64 / 100 && abs(at.y * 2 - cells.y) < cells.y * 76 / 100;
	if (second > 0.5)
	{
		const float its = learned[at];
		closed[at] = (fmod(its, 0.5) > 0.1 ? 0.25 : 0.0) + (middle && its < 0.9 && rim(at, -1) && rim(at, 1) ? 0.5 : 0.0);
		return;
	}
	if (!middle)
	{
		closed[at] = 0.0;
		return;
	}
	if (solid_at(at))
	{
		closed[at] = 1.0;
		return;
	}
	bool edge = false;
	[loop] for (int up = -1; up <= 1 && !edge; up++)
		edge = stays_at(at + int2(0, up)) && !solid_at(at + int2(0, up)) && upright(at + int2(0, up));
	closed[at] = (seen_to_stay(at) ? 0.25 : 0.0) + (edge ? 0.5 : 0.0);
}
)HLSL";

// The mask of a picture frame generation made. What the camera holds is in it on the way from where it was in the frame
// before to where it is in this one, and neither frame's mask fits: pieces of it were left behind in the world, along
// its outline. First (MASK_SOFT) both masks blurred, at a quarter of the size; then (MASK_MIX) the outline on the way
// between the two: 1 is held in place; and 0.5, not held, but no colour is to be taken from there, the gun may be in it.
static const char MASK_SOFT[] = R"HLSL(
Texture2D<float> before : register(t0);
Texture2D<float> now : register(t1);
RWTexture2D<float2> soft : register(u0);
float2 cell(int2 q, int2 size)
{
	static const int2 at[4] = {int2(0, 1), int2(1, 3), int2(2, 0), int2(3, 2)};
	float2 sum = 0.0;
	for (int i = 0; i < 4; i++)
	{
		int2 p = clamp(q * 4 + at[i], int2(0, 0), size - 1);
		sum += float2(before[p] > 0.95 ? 1.0 : 0.0, now[p] > 0.95 ? 1.0 : 0.0);
	}
	return sum * 0.25;
}
// (A group's cells and the five around them, read once: each pixel by itself read every one of its 121 again.)
static const int ROW = 18;
groupshared float2 kept[ROW * ROW];
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint3 in_group : SV_GroupThreadID, uint number : SV_GroupIndex)
{
	uint w, h;
	now.GetDimensions(w, h);
	for (uint i = number; i < uint(ROW * ROW); i += 64)
		kept[i] = cell(int2(group.xy * 8) + int2(i % ROW, i / ROW) - 5, int2(w, h));
	GroupMemoryBarrierWithGroupSync();
	float2 sum = 0.0;
	[loop] for (int y = -5; y <= 5; y++)
		[loop] for (int x = -5; x <= 5; x++)
			sum += kept[(int(in_group.y) + y + 5) * ROW + int(in_group.x) + x + 5] * ((6.0 - abs(x)) * (6.0 - abs(y)));
	soft[id.xy] = sum / 1296.0;
}
)HLSL";
static const char MASK_MIX[] = R"HLSL(
Texture2D<float> before : register(t0);
Texture2D<float> now : register(t1);
Texture2D<float2> soft : register(t2);
RWTexture2D<float> mask : register(u0);
cbuffer how : register(b0) { float part; float unused; };
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	uint w, h, sw, sh;
	now.GetDimensions(w, h);
	soft.GetDimensions(sw, sh);
	int2 p = int2(id.xy), last = int2(sw, sh) - 1;
	if (any(p >= int2(w, h)))
		return;
	float2 at = (float2(p) + 0.5) / 4.0 - 0.5, f = frac(at);
	int2 q = int2(floor(at));
	float2 near_by = lerp(lerp(soft[clamp(q, 0, last)], soft[clamp(q + int2(1, 0), 0, last)], f.x),
		lerp(soft[clamp(q + int2(0, 1), 0, last)], soft[clamp(q + int2(1, 1), 0, last)], f.x), f.y);
	bool a = before[p] > 0.95, b = now[p] > 0.95;
	// (Glass has no outline to go by: which of it is found changes from one frame to the next, and a sight was held in
	// one half and moved in the other. What was found in either frame is held whole.)
	bool glass = (before[p] > 0.5 && !a) || (now[p] > 0.5 && !b);
	bool stays = glass || (part > 0.999 ? b : (a && b) || lerp(near_by.x, near_by.y, part) > 0.47);
	bool maybe = b || (part < 0.999 && a) || (part > 0.999 ? near_by.y : max(near_by.x, near_by.y)) > 0.3;
	mask[p] = stays ? 1.0 : maybe ? 0.5 : 0.0;
}
)HLSL";

// What stays where it is while the camera turns, learned from the picture itself: the rim of a sight and the reticle on
// its glass leave no depth, whatever sight it is. Each cell of 8 pixels is held against the frame before twice: at the
// same place, and at the place the turn took it from. With that rim known, the glass within it is closed on all sides,
// and the mask is filled as for any other sight.
static const char LEARN_SOURCE[] = R"HLSL(
Texture2D<float4> now : register(t0);
Texture2D<float4> before : register(t1);
RWTexture2D<float> score : register(u0);
cbuffer how : register(b0) { row_major float4x4 to_before; float2 size; float far_z; float unused; };
float light(Texture2D<float4> from, int2 p)
{
	return dot(from[clamp(p, int2(0, 0), int2(size) - 1)].rgb, float3(0.3, 0.5, 0.2));
}
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	float2 middle = (float2(id.xy) + 0.5) * 8.0;
	// (Where a sight is when it is aimed with, with room to spare.)
	if (any(middle >= size) || abs(middle.x - 0.5 * size.x) > 0.3 * size.x || abs(middle.y - 0.5 * size.y) > 0.36 * size.y)
		return;
	float4 c = mul(float4(middle.x / size.x * 2.0 - 1.0, 1.0 - middle.y / size.y * 2.0, far_z, 1.0), to_before);
	if (c.w < 1e-6)
		return;
	int2 shift = int2(round(float2(c.x / c.w * 0.5 + 0.5, 0.5 - c.y / c.w * 0.5) * size - middle));
	// (Told by a turn alone, and only by one that takes things clear of where they were.)
	if (dot(shift, shift) < 100)
		return;
	int2 first = int2(id.xy) * 8 - 2;
	float mine[16], least = 10.0, most = -10.0;
	int i;
	for (i = 0; i < 16; i++)
	{
		mine[i] = light(now, first + int2(i % 4, i / 4) * 3 + 1);
		least = min(least, mine[i]);
		most = max(most, mine[i]);
	}
	if (most - least < 0.05)
		return;
	// (An edge is thinner than a cell: the rest of the cell is the world beside it, which goes. So each pixel has a vote
	// of its own: it is as it was here, and not as it was where the turn would have it from; or the other way round.)
	float s = 100.0, g = 100.0, here[16], there[16];
	for (i = 0; i < 16; i++)
		here[i] = there[i] = 0.0;
	[loop] for (int k = 0; k < 5; k++)
	{
		static const int2 ways[5] = {int2(0, 0), int2(2, 0), int2(-2, 0), int2(0, 2), int2(0, -2)};
		float stays[16], goes[16], s_now = 0.0, g_now = 0.0;
		for (i = 0; i < 16; i++)
		{
			int2 p = first + int2(i % 4, i / 4) * 3 + 1 + ways[k];
			stays[i] = abs(mine[i] - light(before, p));
			goes[i] = abs(mine[i] - light(before, p + shift));
			s_now += min(stays[i], 0.1);
			g_now += min(goes[i], 0.1);
		}
		if (s_now < s)
		{
			s = s_now;
			here = stays;
		}
		if (g_now < g)
		{
			g = g_now;
			there = goes;
		}
	}
	int stay = 0, go = 0;
	for (i = 0; i < 16; i++)
	{
		stay += here[i] < 0.025 && there[i] > 0.07 ? 1 : 0;
		go += there[i] < 0.025 && here[i] > 0.07 ? 1 : 0;
	}
	float known = score[id.xy];
	score[id.xy] = saturate(stay >= 3 && stay * 4 >= go ? known + 0.25 : stay == 0 && go >= 2 ? known - 0.34 : known - 0.03);
}
)HLSL";
