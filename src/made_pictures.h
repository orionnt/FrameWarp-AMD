#pragma once
// Which of the game's frames a picture being presented belongs to, and which of that frame's pictures it is.
//
// On an RTX 50 all of a frame's pictures are presented at once, before the game says it presents the next frame, and
// counting presents since that marker is enough. Elsewhere Streamline holds each present back until its time, and the
// pictures come one to three frames after the marker. They come in the order they were made in; which one is being
// shown is told by looking (see picture_probe.h): the game's own picture of a frame is, to the pixel, the copy the
// add-on keeps of that frame. From one such present on it is a matter of counting along.
// (Not safe to call from two threads at once: the caller holds a lock.)
#include <cstdint>
#include <deque>

namespace made
{
struct Picture
{
	uint32_t index = 0;        // the game's frame
	uint32_t before = 0;       // the frame it was made from, with that one
	uint32_t place = 0, size = 1; // which of the frame's pictures (the game's own is the last), of how many
	uint64_t at_us = 0;
	bool same = false;         // none of them was made up: each is the game's frame itself, to be warped
};
enum How { BY_COUNT = 0, BY_ORDER = 1 };

class Pictures
{
public:
	// Frame generation ran for the first of the pictures it makes of frame `index`, shown as `size` in all.
	void ran(uint32_t index, uint32_t size, uint64_t now, bool same = false)
	{
		if (!line_.empty() && now - line_.back().at_us > STALE)
		{
			first_ += line_.size();
			line_.clear();
			next_ = first_;
		}
		const uint32_t before = have_ ? index_ : index - 1;
		index_ = index;
		have_ = true;
		for (uint32_t i = 0; i < size; i++)
			line_.push_back({index, before, i, size, now, same});
		while (line_.size() > 96)
		{
			line_.pop_front();
			first_++;
		}
	}
	// The next picture is presented. (Its number, for saw(): serial() before this.)
	How shown(uint64_t now, Picture &out)
	{
		serial_++;
		if (next_ < first_)
			next_ = first_;
		if (next_ - first_ >= line_.size() || now - line_[static_cast<size_t>(next_ - first_)].at_us > STALE)
			return BY_COUNT;
		out = line_[static_cast<size_t>(next_ - first_)];
		next_++;
		return BY_ORDER;
	}
	uint64_t serial() const
	{
		return serial_;
	}
	// Present number `serial` was seen to show the game's own picture of frame `index`. False: it is not in the line.
	// `moved`: by how many pictures the line was off.
	bool saw(uint64_t serial, uint32_t index, int64_t &moved)
	{
		// (Where all of a frame's pictures are the same, any of them will do: if the one in the line then is of this frame,
		// the line is right. Wrong by one it shows at the next.)
		const uint64_t then = next_ - (serial_ - serial);
		if (next_ >= serial_ - serial && then >= first_ && then - first_ < line_.size() && line_[static_cast<size_t>(then - first_)].same && line_[static_cast<size_t>(then - first_)].index == index)
		{
			moved = 0;
			return true;
		}
		bool found = false;
		for (size_t i = 0; i < line_.size(); i++)
			if (line_[i].index == index && (line_[i].same || line_[i].place + 1 == line_[i].size))
			{
				const int64_t by = static_cast<int64_t>(first_ + i + (serial_ - serial) - next_);
				if (!found || (by < 0 ? -by : by) < (moved < 0 ? -moved : moved))
					moved = by;
				found = true;
			}
		if (found)
			next_ += static_cast<uint64_t>(moved);
		return found;
	}
	void forget()
	{
		const uint64_t serial = serial_;
		*this = Pictures();
		serial_ = serial;
	}
	bool last(uint32_t &index) const
	{
		index = index_;
		return have_;
	}

private:
	static constexpr uint64_t STALE = 250000;
	std::deque<Picture> line_;       // every picture made, in order, the game's own among them
	uint64_t first_ = 0, next_ = 0;  // the number of the first in the line; of the one shown next
	uint64_t serial_ = 0;
	uint32_t index_ = 0;
	bool have_ = false;
};
} // namespace made
