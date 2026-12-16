#pragma once
// What the warp is given. The interface is that of reflex2-warp-lab's wrapper around NVIDIA's Frame Warp, so the rest of
// the add-on did not have to change. Here it is done by openwarp.cpp, without NVIDIA's runtime.
//
// Matrices are 16 floats, row-major, row-vector convention:
//   clip = worldPos * WorldToView * ViewToClip
#include <d3d12.h>
#include <cstdint>
#include <string>

struct NVSDK_NGX_Parameter;
struct NVSDK_NGX_Handle;

struct WarpInputs {
    // Inputs must be in NON_PIXEL_SHADER_RESOURCE, output in UNORDERED_ACCESS.
    ID3D12Resource* colour = nullptr;  // the picture to warp
    ID3D12Resource* depth = nullptr;   // device depth (red channel is read raw)
    ID3D12Resource* output = nullptr;  // warped result
    // Optional, both or neither: the picture with the HUD on it and the HUD's own colour and alpha (the same size as
    // `colour`, which is then the picture without the HUD). The runtime then leaves the HUD where it is:
    //   out = backbuffer(here) + (colour(warped from) - colour(here)) * (1 - ui.alpha(here))
    ID3D12Resource* backbuffer = nullptr;
    ID3D12Resource* uiColorAlpha = nullptr;
    // Optional: red above 0.75 marks a pixel the runtime is to leave where it is, any above zero one that no colour is to
    // be taken from for another place (Latewarp.NoWarpMask), and the part
    // of that texture that covers the picture.
    ID3D12Resource* noWarpMask = nullptr;
    uint32_t maskWidth = 0, maskHeight = 0;
    uint32_t width = 0, height = 0;            // picture and output
    uint32_t depthWidth = 0, depthHeight = 0;  // the part of the depth texture that holds the frame
    bool depthInverted = false;
    // "rendered" = the camera the picture was drawn with, "target" = the camera to warp to.
    const float* renderedWorldToView = nullptr;
    const float* renderedViewToClip = nullptr;
    const float* targetWorldToView = nullptr;
    const float* targetViewToClip = nullptr;
    // Optional: a 128-byte buffer (Latewarp.MatrixBuffer) the card reads the two cameras from when it runs the warp,
    // in place of the four pointers above: write it with buildMatrixBuffer(), as late as you like.
    ID3D12Resource* matrixBuffer = nullptr;
    // `colour` holds numbers and not colours (the black view): no mixing of neighbouring pixels.
    bool exact = false;
    // The parts of the HUD that stand in the world (quest markers, names) go with the world.
    bool worldIcons = false;
    // The HUD is the one of the last call (another picture of the same frame): what was told of it is used again.
    bool sameHud = false;
    // The camera the game laid the HUD out with (null: the one the frame was drawn with). A frame drawn ahead has the
    // world turned on from the game's own camera; its markers and names are still where that camera has them.
    const float* hudWorldToView = nullptr;
    // What this frame has not got (past its edge, behind the gun) is taken from earlier frames where they have it.
    bool earlierFrames = false;
    // This one is kept as an earlier frame for those to come (not one frame generation made: its own edges are made up).
    bool keepView = true;
    // The picture is one frame generation made: what the gun hid from it is taken from earlier frames.
    bool generated = false;
    // Nothing is warped: `colour` is only kept as an earlier frame (with its camera, its mask and its place).
    bool keepOnly = false;
    // No picture is wanted: only what is kept from frame to frame is brought up to this one (the add-on's extra frames warp it).
    bool prepareOnly = false;
    // One more warp of a frame that was prepared: lastPlate() and lastHud() after that call (below 0: not one).
    int againPlate = -1, againHud = -1;
    // Where the camera stands, three numbers in metres (null: not known).
    const double* place = nullptr;
    // For a picture frame generation made between two of the game's frames (and, with `part` 1, for the game's own): the
    // two frames themselves, without their HUD. What frame generation could not make is made of these (see "Made anew").
    struct Fresh {
        ID3D12Resource *colour = nullptr, *mask = nullptr;            // the newer frame (`depth` above is its own), and its gun
        ID3D12Resource *motion = nullptr;                             // the game's motion vectors of it (optional)
        ID3D12Resource *before = nullptr, *beforeMask = nullptr, *beforeDepth = nullptr; // the older frame, its gun and its depth (optional)
        const float *worldToView = nullptr, *viewToClip = nullptr, *beforeWorldToView = nullptr, *beforeViewToClip = nullptr;
        const double *place = nullptr, *beforePlace = nullptr;
        float part = 1;                                               // how far on the way from the older to the newer
        float motionScale[2] = {1, 1};                                // times this, a motion vector is a share of the picture
        bool firstPerson = false;
    } fresh;
};

class Latewarp {
public:
    // (The folders are for a warp that loads a library. This one needs none.)
    bool init(ID3D12Device* device, const std::wstring& featureDir, const std::wstring& logDir);
    // Records one evaluation into `list`. NGX replaces the descriptor heaps on the command list.
    bool evaluate(ID3D12GraphicsCommandList* list, const WarpInputs& in);
    int lastPlate() const { return lastPlate_; }
    int lastHud() const { return lastHud_; }
    // What the last pictures' motion vectors were found to be (some frames late): their scale in pixels, whether they are
    // trusted, whether the gun's are; the gun's motion, the picture's; how many places agreed with the camera, of how many.
    bool motionTold(float out[12]) const;
    void newHistoryForTest();
    void sameMomentForTest();
    void releaseFeature();  // caller must make sure the GPU is idle
    // The 32 floats of Latewarp.MatrixBuffer: [0..15] M = target clip -> rendered clip, [16..31] inverse(M).
    static void buildMatrixBuffer(float out[32], const float* targetWorldToView, const float* targetViewToClip,
                                  const float* renderedWorldToView, const float* renderedViewToClip);

    bool ready() const { return supported_; }
    bool tried() const { return tried_; }
    const std::string& status() const { return status_; }
    uint32_t lastResult() const { return lastResult_; }

private:
    bool check(uint32_t result, const char* what);
    ID3D12Device* device_ = nullptr;
    NVSDK_NGX_Parameter* params_ = nullptr;
    NVSDK_NGX_Handle* feature_ = nullptr;
    uint32_t width_ = 0, height_ = 0, frameId_ = 0, lastResult_ = 0;
    int lastPlate_ = -1, lastHud_ = -1;
    bool tried_ = false, supported_ = false;
    float mats_[4][16] = {};
    std::string status_ = "not initialised";
};

void logf(const char* fmt, ...);
