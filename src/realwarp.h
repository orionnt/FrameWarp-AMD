#pragma once
// The warp for the mode in which no picture is made up by frame generation: each of the game's frames is shown twice (or
// more), every time turned and moved to where the player looks by then. See realwarp.hlsl.h for what is done on the card.
#include <d3d12.h>
#include <wrl/client.h>
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

class RealWarp
{
public:
	// One of the game's frames. All readable by compute shaders; they are read (and copied) by prepare() only.
	struct Frame
	{
		ID3D12Resource *scene = nullptr, *layer = nullptr, *depth = nullptr, *motion = nullptr; // (layer, motion: may be null)
		uint32_t width = 0, height = 0, depthWidth = 0, depthHeight = 0;
		const float *worldToView = nullptr, *viewToClip = nullptr; // the camera it was drawn with (turn only), its lens
		const float *hudWorldToView = nullptr;                     // the one its HUD was laid out with (null: the same)
		const double *place = nullptr;                             // where the camera stands, metres (null: not known)
		float motionScale[2] = {1, 1};                             // times this, a motion vector is a share of the picture
		bool firstPerson = true;
		const double *arm = nullptr;                               // from outside: from what is looked at to the camera, metres right, on, up (null: not known)
		bool cut = false;                                          // nothing before it is of use
	};
	// One picture of the frame last prepared.
	struct Picture
	{
		ID3D12Resource *output = nullptr;              // in UNORDERED_ACCESS
		D3D12_GPU_VIRTUAL_ADDRESS cameras = 0;         // Latewarp::buildMatrixBuffer's 128 bytes
		ID3D12Resource *scene = nullptr, *layer = nullptr, *motion = nullptr; // the frame's, as for prepare() (readable)
		float ahead = 0;                               // how far past the frame what moves by itself is shown, in frames (-0.5: halfway from the frame before)
		bool moved = false;                            // the camera has moved, and not only turned, or something else has
		bool drawOut = true;
	};
	bool init(ID3D12Device *device, std::string &why);
	bool ready() const { return ready_; }
	bool prepare(ID3D12GraphicsCommandList *list, const Frame &frame);
	bool make(ID3D12GraphicsCommandList *list, const Picture &picture);
	void forget() { kept_ = 0; any_ = hud_kept_ = false; }
	ID3D12Resource *held() const { return held_[at_].get(); } // (for the test; NON_PIXEL_SHADER_RESOURCE)
	// (The same: where that was in the frame before; of the HUD, where its cover is known and how what stays of it looks.)
	ID3D12Resource *carried() const { return carried_[turn_].get(); }
	ID3D12Resource *facts() const { return facts_.get(); } // (ints; 38: above 0 in a car)
	ID3D12Resource *known() const { return known_[turn_].get(); }
	ID3D12Resource *look() const { return look_.get(); }
	// (The frames it keeps, for what a picture of the newest one does not show. 0 the newest; false: there is none.)
	struct Kept { ID3D12Resource *scene, *depth, *held; const float *view, *clip; const double *place; uint32_t age, behind; }; // (`behind`: how many it had before it itself, to tell what is held by)
	bool kept(uint32_t i, Kept &to) const
	{
		if (i > kept_ || !any_) return false;
		const uint32_t it = i == 0 ? at_ : before_[i - 1];
		const Camera &c = camera_[it];
		to = {scene_[it].get(), depth_[it].get(), held_[it].get(), c.view, c.clip, c.place, camera_[at_].number - c.number, c.behind};
		return true;
	}
	bool seen_before() const { return kept_ > 0; } // (else nothing of the HUD has been told yet: what goes() says is a guess)
	ID3D12Resource *score() const { return score_[turn_].get(); }
	ID3D12Resource *goes() const { return goes_[turn_].get(); }
	// (For the test: how long each pass takes.)
	static constexpr int LAST = 20;
	ID3D12QueryHeap *clock = nullptr;
	uint32_t ticks = 0;
	std::vector<int> ticked;

private:
	static constexpr uint32_t SRVS = 33, UAVS = 19, VIEWS = SRVS + UAVS, SETS = 768, HOW = 1024, KEYS = 4, RING = KEYS + 2, PARTS = 1024, EACH = 48;
	enum Pass { BEGIN, SOLID, GLASS, HOLD, WIPE, LAND, SHRINK, REMEMBER, LABEL, JOIN, CLEAR_PARTS, NUMBER_PARTS, COMPARE, DECIDE, TELL, KEEP, COVERAGE, REACH, MAIN, THOROUGH, MEND, PASSES };
	struct Texture
	{
		Microsoft::WRL::ComPtr<ID3D12Resource> it;
		D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
		ID3D12Resource *get() const { return it.Get(); }
	};
	struct How
	{
		float back[KEYS + 1][16], forth[KEYS + 1][16], to_hud[16], hud_before[16];
		float size[2], dsize[2], motion_scale[2], clip_z, near_z, ahead;
		uint32_t frames, flags;
		float edge_history;
		float ages[4];
		float with_car[16], lens[4], anchor[4];
	};
	struct Camera
	{
		uint32_t behind = 0;
		float view[16], clip[16], hud[16];
		double place[3];
		uint32_t number; // (of the frames made ready)
		double arm[3]; // (in the world)
		bool has_arm;
	};
	struct Bind
	{
		uint32_t slot;       // its register
		ID3D12Resource *it;
		Texture *own;        // ours: its state is seen to
	};
	bool objects(const Frame &frame);
	bool texture(Texture &to, uint32_t width, uint32_t height, DXGI_FORMAT format, bool written);
	bool buffer(Texture &to, uint64_t bytes);
	void turn(ID3D12GraphicsCommandList *list, Texture &one, D3D12_RESOURCE_STATES to);
	void run(ID3D12GraphicsCommandList *list, Pass pass, const std::vector<Bind> &reads, const std::vector<Bind> &writes, const How &how,
		D3D12_GPU_VIRTUAL_ADDRESS cameras, uint32_t across, uint32_t down, uint32_t times = 1, ID3D12Resource *indirect = nullptr);
	Bind own(uint32_t slot, Texture &one) { return {slot, one.get(), &one}; }
	static Bind given(uint32_t slot, ID3D12Resource *one) { return {slot, one, nullptr}; }

	ID3D12Device *device_ = nullptr;
	std::atomic<bool> ready_{false};
	bool tried_ = false;
	Microsoft::WRL::ComPtr<ID3D12RootSignature> signature_;
	Microsoft::WRL::ComPtr<ID3D12CommandSignature> indirect_;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> pipelines_[PASSES];
	Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> heap_;
	Microsoft::WRL::ComPtr<ID3D12Resource> numbers_;
	uint8_t *map_ = nullptr;
	uint32_t step_ = 0, next_ = 0;
	uint32_t like_[8] = {}, number_ = 0;
	std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> old_; // (a size no longer used: the card may still be at it)
	Texture scene_[RING], depth_[RING], held_[RING], solid_, score_[2], carried_[2], lands_, held_lands_, cover_[2], known_[2], goes_[2], look_, prior_, facts_, labels_, parts_, rest_, rest_count_, gaps_, gaps_count_;
	Camera camera_[RING] = {};
	// Of the frames before the newest one the last is kept, and KEYS others, each a piece of turn from the next: what comes
	// out from behind the gun on one side went in on the other a good while ago.
	uint32_t at_ = 0, turn_ = 0;              // the newest frame's place; of the two
	uint32_t before_[KEYS + 1] = {}, kept_ = 0; // the places of those before it, the last one first; how many
	bool any_ = false;
	bool hud_kept_ = false, has_motion_ = false, has_hud_ = false, first_person_ = false;
	How how_ = {};
};
