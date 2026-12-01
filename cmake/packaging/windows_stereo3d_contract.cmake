include_guard(GLOBAL)

# Pinned Stereo 3D companion payloads (Depth-Anything-V2-Small ncnn model and
# the ReShade SuperDepth3D bridge add-on) verified by SHA-256 at staging time
# and selectable individually in the Windows installer.
set(SUNSHINE_STEREO3D_MODEL_RELEASE_TAG "v0.1.0-stereo3d")
set(SUNSHINE_STEREO3D_RESHADE_RELEASE_TAG "v0.1.0-stereo3d")
set(SUNSHINE_STEREO3D_MODEL_DESTINATION "${SUNSHINE_ASSETS_DIR}/models/stereo3d")
set(SUNSHINE_STEREO3D_RESHADE_DESTINATION "plugins/stereo3d-reshade")
set(SUNSHINE_STEREO3D_MODEL_FILES
    dpt256.param
    dpt256.bin)
set(SUNSHINE_STEREO3D_RESHADE_FILES
    vibepollo_stereo3d.addon64
    vibepollo_stereo3d.addon32
    stereo3d_bridge_cli.py
    README.md)

set(_stereo3d_model_default OFF)
set(_stereo3d_reshade_default OFF)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|amd64|x86_64|x64)$")
    if(SUNSHINE_ENABLE_STEREO_DEPTH)
        set(_stereo3d_model_default ON)
    endif()
    set(_stereo3d_reshade_default ON)
endif()

option(SUNSHINE_BUNDLE_STEREO3D_AI_MODEL
    "Stage and bundle the pinned AI depth model as an optional installer component"
    ${_stereo3d_model_default})
option(SUNSHINE_BUNDLE_STEREO3D_RESHADE
    "Stage and bundle the pinned ReShade SuperDepth3D bridge addon as an optional installer component"
    ${_stereo3d_reshade_default})

unset(_stereo3d_model_default)
unset(_stereo3d_reshade_default)
