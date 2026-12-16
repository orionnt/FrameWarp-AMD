#pragma once
// Holding the game back from working ahead (what Reflex does; NeuralHub answers Reflex without it while frame generation
// runs). A frame the game has handed over before the card is done with the one before only waits, and every millisecond of
// that is delay. So each frame is begun just late enough that it is handed over `margin_` before the card is free for it.
// Nothing is foretold from frame times (a frame held back too long would make the next seem to have more time still):
// what is measured is how long each frame did wait, and the moment frames begin is moved by that.
// (Not safe to call from two threads at once: the caller holds a lock.)
#include <algorithm>
#include <cstdint>

class LowLag
{
public:
	// (How much is learned: as little as leaves the card idle for a tenth of a millisecond a frame on average. Worked out
	// with tests/low_lag_test.py, which gives the waits measured in play; one frame in ten comes a little late, where one in
	// thirty did, and frames wait 1.5 ms less.)
	static constexpr double LEAST = 300, MOST = 4000, SPARE = 0;
	// The game has handed frame `index` over to be shown.
	void handed_over(uint32_t index, uint64_t now)
	{
		Frame &one = at(index);
		one.handed = now;
		const Frame &before = frames_[(index - 1) & 63];
		if (before.index == index - 1 && before.shown != 0)
			waited(index, static_cast<double>(before.shown) - static_cast<double>(now));
	}
	// The first picture of frame `index` is shown: the card is done with it.
	void shown(uint32_t index, uint64_t now)
	{
		Frame &one = at(index);
		if (one.shown != 0)
			return;
		one.shown = now;
		if (have_ && index - newest_ < 8 && index != newest_)
		{
			const double took = static_cast<double>(now - newest_us_) / (index - newest_);
			if (took > 1000 && took < 100000)
				period_ = period_ == 0 ? took : period_ + 0.1 * (took - period_);
		}
		newest_ = index;
		newest_us_ = now;
		have_ = true;
		const Frame &after = frames_[(index + 1) & 63];
		if (after.index == index + 1 && after.handed != 0)
			waited(index + 1, static_cast<double>(now) - static_cast<double>(after.handed));
	}
	// The game is about to begin frame `index`: how long it is to wait (microseconds).
	uint64_t hold(uint32_t index, uint64_t now)
	{
		if (!have_ || period_ == 0 || now - newest_us_ > 200000 || index - newest_ > 8)
		{
			offset_ = -period_;
			return 0;
		}
		const double due = static_cast<double>(newest_us_) + (static_cast<double>(index - newest_) - 2.0) * period_ + offset_;
		const double wait = due - static_cast<double>(now);
		// (Never more than a frame's time: whatever goes wrong, the game goes on.)
		return wait <= 0 ? 0 : static_cast<uint64_t>(std::min({wait, period_, 40000.0}));
	}
	void forget()
	{
		*this = LowLag();
	}
	double margin() const { return margin_; }
	double wait_sum = 0;
	uint32_t waits = 0;

private:
	struct Frame
	{
		uint32_t index = 0xFFFFFFFFu;
		uint64_t handed = 0, shown = 0;
	};
	Frame &at(uint32_t index)
	{
		Frame &one = frames_[index & 63];
		if (one.index != index)
			one = {index, 0, 0};
		return one;
	}
	void waited(uint32_t, double us)
	{
		wait_sum += us;
		waits++;
		margin_ = std::clamp(margin_ + (us < SPARE ? 150.0 : -20.0), LEAST, MOST);
		// (One late frame is most often chance, and no reason to begin all that follow much earlier: `margin_` sees to it if not.)
		const double off = us - margin_;
		offset_ = std::clamp(offset_ + 0.12 * std::clamp(off, -20000.0, 20000.0), -1.5 * period_, period_);
	}
	Frame frames_[64];
	uint32_t newest_ = 0;
	uint64_t newest_us_ = 0;
	double period_ = 0, offset_ = 0, margin_ = 3000;
	bool have_ = false;
};
