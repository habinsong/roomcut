# RoomcutCore tests. Enabled with -DROOMCUT_BUILD_TESTS=ON.
# Host-side unit tests; no CoreAudio/coreaudiod involvement.

add_executable(test_ring test_ring.c)
target_link_libraries(test_ring PRIVATE roomcut_protocol)
target_compile_options(test_ring PRIVATE -Wall -Wextra)
find_package(Threads REQUIRED)
target_link_libraries(test_ring PRIVATE Threads::Threads)

add_test(NAME ring COMMAND test_ring)

# RingRegion (Mach memory-entry handoff) test. Compiles the engine's RingRegion
# directly; no CoreAudio device needed — it maps the same entry twice in-process.
add_executable(test_ring_region
  ${CMAKE_SOURCE_DIR}/engine/tests/test_ring_region.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/RingRegion.cpp)
target_include_directories(test_ring_region PRIVATE
  ${CMAKE_SOURCE_DIR}/engine/include)
target_link_libraries(test_ring_region PRIVATE roomcut_protocol)
target_compile_options(test_ring_region PRIVATE -Wall -Wextra)

add_test(NAME ring_region COMMAND test_ring_region)

# HELLO handshake end-to-end: real mach_msg port-descriptor transfer of the
# memory-entry send-right between an engine thread and a driver thread.
add_executable(test_handshake
  ${CMAKE_SOURCE_DIR}/engine/tests/test_handshake.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/Handshake.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/RingRegion.cpp
  ${CMAKE_SOURCE_DIR}/driver/RoomcutHAL/src/RoomcutTransport.c)
target_include_directories(test_handshake PRIVATE
  ${CMAKE_SOURCE_DIR}/engine/include
  ${CMAKE_SOURCE_DIR}/driver/RoomcutHAL/include)
target_link_libraries(test_handshake PRIVATE roomcut_protocol Threads::Threads)
target_compile_options(test_handshake PRIVATE -Wall -Wextra)

add_test(NAME handshake COMMAND test_handshake)

# Per-app volume: the driver's client table on its own.
add_executable(test_driver_clients
  ${CMAKE_CURRENT_SOURCE_DIR}/test_driver_clients.c
  ${CMAKE_SOURCE_DIR}/driver/RoomcutHAL/src/RoomcutClients.c)
target_include_directories(test_driver_clients PRIVATE ${CMAKE_SOURCE_DIR}/driver/RoomcutHAL/include)
target_link_libraries(test_driver_clients PRIVATE roomcut_protocol Threads::Threads "-framework CoreFoundation")
target_compile_options(test_driver_clients PRIVATE -Wall -Wextra)
add_test(NAME driver_clients COMMAND test_driver_clients)

add_executable(test_handshake_validation
  ${CMAKE_SOURCE_DIR}/engine/tests/test_handshake_validation.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/Handshake.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/RingRegion.cpp
  ${CMAKE_SOURCE_DIR}/driver/RoomcutHAL/src/RoomcutTransport.c)
target_include_directories(test_handshake_validation PRIVATE
  ${CMAKE_SOURCE_DIR}/engine/include ${CMAKE_SOURCE_DIR}/driver/RoomcutHAL/include)
target_link_libraries(test_handshake_validation PRIVATE roomcut_protocol Threads::Threads)
target_compile_options(test_handshake_validation PRIVATE -Wall -Wextra)
add_test(NAME handshake_validation COMMAND test_handshake_validation)
set_tests_properties(handshake_validation PROPERTIES TIMEOUT 30)

# Heartbeat / HEALTH_CHECK liveness: live peer round-trip + dead-peer timeout
# (the EngineLost signal).
add_executable(test_heartbeat
  ${CMAKE_SOURCE_DIR}/engine/tests/test_heartbeat.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/Heartbeat.cpp
  ${CMAKE_SOURCE_DIR}/driver/RoomcutHAL/src/RoomcutTransport.c)
target_include_directories(test_heartbeat PRIVATE
  ${CMAKE_SOURCE_DIR}/engine/include
  ${CMAKE_SOURCE_DIR}/driver/RoomcutHAL/include)
target_link_libraries(test_heartbeat PRIVATE roomcut_protocol Threads::Threads)
target_compile_options(test_heartbeat PRIVATE -Wall -Wextra)

add_test(NAME heartbeat COMMAND test_heartbeat)

add_executable(test_mach_cleanup
  ${CMAKE_SOURCE_DIR}/engine/tests/test_mach_cleanup.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/Heartbeat.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/Control.cpp
  ${CMAKE_SOURCE_DIR}/driver/RoomcutHAL/src/RoomcutTransport.c)
target_include_directories(test_mach_cleanup PRIVATE
  ${CMAKE_SOURCE_DIR}/engine/include ${CMAKE_SOURCE_DIR}/driver/RoomcutHAL/include)
target_link_libraries(test_mach_cleanup PRIVATE roomcut_protocol Threads::Threads)
target_compile_options(test_mach_cleanup PRIVATE -Wall -Wextra)
add_test(NAME mach_cleanup COMMAND test_mach_cleanup)
set_tests_properties(mach_cleanup PROPERTIES TIMEOUT 10)

# Control plane params readback: app/CLI side request helpers against a small
# in-process Mach service, no CoreAudio device.
add_executable(test_control
  ${CMAKE_SOURCE_DIR}/engine/tests/test_control.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/Control.cpp)
target_include_directories(test_control PRIVATE
  ${CMAKE_SOURCE_DIR}/engine/include ${CMAKE_SOURCE_DIR}/core ${CMAKE_SOURCE_DIR}/core/dsp)
target_link_libraries(test_control PRIVATE roomcut_protocol Threads::Threads)
target_compile_options(test_control PRIVATE -Wall -Wextra)

add_test(NAME control COMMAND test_control)

add_executable(test_control_validation
  ${CMAKE_SOURCE_DIR}/engine/tests/test_control_validation.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/Control.cpp)
target_include_directories(test_control_validation PRIVATE ${CMAKE_SOURCE_DIR}/engine/include)
target_link_libraries(test_control_validation PRIVATE roomcut_protocol Threads::Threads)
target_compile_options(test_control_validation PRIVATE -Wall -Wextra)
add_test(NAME control_validation COMMAND test_control_validation)

add_executable(test_engine_connection
  ${CMAKE_SOURCE_DIR}/engine/tests/test_engine_connection.cpp
  ${CMAKE_SOURCE_DIR}/engine/client/EngineConnection.cpp)
target_include_directories(test_engine_connection PRIVATE ${CMAKE_SOURCE_DIR}/engine/client)
target_link_libraries(test_engine_connection PRIVATE roomcut_protocol Threads::Threads)
target_compile_options(test_engine_connection PRIVATE -Wall -Wextra)
add_test(NAME engine_connection COMMAND test_engine_connection)

# Real C shim and Mach transport; all HAL calls and service lookup are local fakes.
add_executable(test_client_volume
  ${CMAKE_SOURCE_DIR}/engine/tests/test_client_volume.cpp
  ${CMAKE_SOURCE_DIR}/engine/client/ClientShim.cpp
  ${CMAKE_SOURCE_DIR}/engine/client/CoreAudioDevices.cpp
  ${CMAKE_SOURCE_DIR}/engine/client/EngineConnection.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/Control.cpp)
target_include_directories(test_client_volume PRIVATE
  ${CMAKE_SOURCE_DIR}/engine/client/include ${CMAKE_SOURCE_DIR}/engine/include
  ${CMAKE_SOURCE_DIR}/core/dsp)
target_link_libraries(test_client_volume PRIVATE RoomcutCore Threads::Threads "-framework CoreFoundation")
target_compile_options(test_client_volume PRIVATE -Wall -Wextra)
add_test(NAME client_volume COMMAND test_client_volume)
set_tests_properties(client_volume PROPERTIES TIMEOUT 20)

add_executable(test_client_devices
  ${CMAKE_SOURCE_DIR}/engine/tests/test_client_devices.cpp
  ${CMAKE_SOURCE_DIR}/engine/client/ClientShim.cpp
  ${CMAKE_SOURCE_DIR}/engine/client/CoreAudioDevices.cpp
  ${CMAKE_SOURCE_DIR}/engine/client/EngineConnection.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/Control.cpp)
target_include_directories(test_client_devices PRIVATE
  ${CMAKE_SOURCE_DIR}/engine/client/include ${CMAKE_SOURCE_DIR}/engine/include
  ${CMAKE_SOURCE_DIR}/core/dsp)
target_link_libraries(test_client_devices PRIVATE RoomcutCore Threads::Threads "-framework CoreFoundation")
target_compile_options(test_client_devices PRIVATE -Wall -Wextra)
add_test(NAME client_devices COMMAND test_client_devices)
set_tests_properties(client_devices PROPERTIES TIMEOUT 20)

# Lifecycle state machines: pure (state,event) transitions + §4.5 wire
# projection. No IPC/device — fully deterministic.
add_executable(test_lifecycle
  ${CMAKE_SOURCE_DIR}/engine/tests/test_lifecycle.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/Lifecycle.cpp)
target_include_directories(test_lifecycle PRIVATE
  ${CMAKE_SOURCE_DIR}/engine/include)
target_link_libraries(test_lifecycle PRIVATE roomcut_protocol)
target_compile_options(test_lifecycle PRIVATE -Wall -Wextra)

add_test(NAME lifecycle COMMAND test_lifecycle)

# Streaming band-limited resampler for the render path.
# Header-only; no IPC/device. Verifies contiguous consumption + interpolation.
add_executable(test_resampler
  ${CMAKE_SOURCE_DIR}/engine/tests/test_resampler.cpp)
target_include_directories(test_resampler PRIVATE
  ${CMAKE_SOURCE_DIR}/engine/include)
target_compile_options(test_resampler PRIVATE -Wall -Wextra)

add_test(NAME resampler COMMAND test_resampler)

add_executable(test_resampler_quality ${CMAKE_SOURCE_DIR}/engine/tests/test_resampler_quality.cpp)
target_include_directories(test_resampler_quality PRIVATE ${CMAKE_SOURCE_DIR}/engine/include)
target_compile_options(test_resampler_quality PRIVATE -Wall -Wextra)
add_test(NAME resampler_quality COMMAND test_resampler_quality)

# DSP: Biquad frequency response (analytic + empirical) — header-only, no deps.
add_executable(test_biquad ${CMAKE_SOURCE_DIR}/core/tests/test_biquad.cpp)
target_include_directories(test_biquad PRIVATE ${CMAKE_SOURCE_DIR}/core/dsp)
target_compile_options(test_biquad PRIVATE -Wall -Wextra)

add_test(NAME biquad COMMAND test_biquad)

# DSP: 10-band graphic EQ — header-only, no deps.
add_executable(test_graphic_eq ${CMAKE_SOURCE_DIR}/core/tests/test_graphic_eq.cpp)
target_include_directories(test_graphic_eq PRIVATE ${CMAKE_SOURCE_DIR}/core/dsp)
target_compile_options(test_graphic_eq PRIVATE -Wall -Wextra)

add_test(NAME graphic_eq COMMAND test_graphic_eq)

# DSP: look-ahead brickwall limiter — header-only, no deps.
add_executable(test_limiter ${CMAKE_SOURCE_DIR}/core/tests/test_limiter.cpp)
target_include_directories(test_limiter PRIVATE ${CMAKE_SOURCE_DIR}/core/dsp)
target_compile_options(test_limiter PRIVATE -Wall -Wextra)

add_test(NAME limiter COMMAND test_limiter)

# DSP: one virtual loudspeaker at an azimuth (ITD + head shadow) — header-only.
add_executable(test_virtual_speaker ${CMAKE_SOURCE_DIR}/core/tests/test_virtual_speaker.cpp)
target_include_directories(test_virtual_speaker PRIVATE ${CMAKE_SOURCE_DIR}/core/dsp)
target_compile_options(test_virtual_speaker PRIVATE -Wall -Wextra)

add_test(NAME virtual_speaker COMMAND test_virtual_speaker)

# DSP: the stereo mix on two head-anchored virtual speakers — header-only.
add_executable(test_surround_stage ${CMAKE_SOURCE_DIR}/core/tests/test_surround_stage.cpp)
target_include_directories(test_surround_stage PRIVATE ${CMAKE_SOURCE_DIR}/core/dsp)
target_compile_options(test_surround_stage PRIVATE -Wall -Wextra)

add_test(NAME surround_stage COMMAND test_surround_stage)

# DSP: every Space > Surround choice is audible, level-matched and not dull, on genre programmes.
add_executable(test_surround_modes ${CMAKE_SOURCE_DIR}/core/tests/test_surround_modes.cpp)
target_include_directories(test_surround_modes PRIVATE ${CMAKE_SOURCE_DIR}/core/dsp ${CMAKE_SOURCE_DIR}/core/tests)
target_compile_options(test_surround_modes PRIVATE -Wall -Wextra)
add_test(NAME surround_modes COMMAND test_surround_modes)

# The speaker stage: the mix taken apart, and its parts placed around the listener.
add_executable(test_scene_splitter ${CMAKE_SOURCE_DIR}/core/tests/test_scene_splitter.cpp)
target_include_directories(test_scene_splitter PRIVATE ${CMAKE_SOURCE_DIR}/core/dsp)
target_compile_options(test_scene_splitter PRIVATE -Wall -Wextra)
add_test(NAME scene_splitter COMMAND test_scene_splitter)

add_executable(test_speaker_stage ${CMAKE_SOURCE_DIR}/core/tests/test_speaker_stage.cpp)
target_include_directories(test_speaker_stage PRIVATE ${CMAKE_SOURCE_DIR}/core/dsp ${CMAKE_SOURCE_DIR}/core/tests)
target_compile_options(test_speaker_stage PRIVATE -Wall -Wextra)
add_test(NAME speaker_stage COMMAND test_speaker_stage)

add_executable(test_speaker_chain ${CMAKE_SOURCE_DIR}/core/tests/test_speaker_chain.cpp)
target_include_directories(test_speaker_chain PRIVATE ${CMAKE_SOURCE_DIR}/core/dsp ${CMAKE_SOURCE_DIR}/core/tests)
target_compile_options(test_speaker_chain PRIVATE -Wall -Wextra)
add_test(NAME speaker_chain COMMAND test_speaker_chain)

add_executable(test_auto_surround ${CMAKE_SOURCE_DIR}/core/tests/test_auto_surround.cpp)
target_include_directories(test_auto_surround PRIVATE ${CMAKE_SOURCE_DIR}/core/dsp)
target_compile_options(test_auto_surround PRIVATE -Wall -Wextra)
add_test(NAME auto_surround COMMAND test_auto_surround)
add_executable(test_sample_rates ${CMAKE_SOURCE_DIR}/core/tests/test_sample_rates.cpp)
target_include_directories(test_sample_rates PRIVATE ${CMAKE_SOURCE_DIR}/core/dsp)
target_compile_options(test_sample_rates PRIVATE -Wall -Wextra)
add_test(NAME sample_rates COMMAND test_sample_rates)

# DSP: low-volume loudness compensation.
add_executable(test_loudness_contour ${CMAKE_SOURCE_DIR}/core/tests/test_loudness_contour.cpp)
target_include_directories(test_loudness_contour PRIVATE ${CMAKE_SOURCE_DIR}/core/dsp)
target_compile_options(test_loudness_contour PRIVATE -Wall -Wextra)
add_test(NAME loudness_contour COMMAND test_loudness_contour)

add_executable(test_linear_phase ${CMAKE_SOURCE_DIR}/core/tests/test_linear_phase.cpp)
target_include_directories(test_linear_phase PRIVATE ${CMAKE_SOURCE_DIR}/core/dsp)
target_compile_options(test_linear_phase PRIVATE -Wall -Wextra)
add_test(NAME linear_phase COMMAND test_linear_phase)

add_executable(test_track_gain ${CMAKE_SOURCE_DIR}/core/tests/test_track_gain.cpp)
target_include_directories(test_track_gain PRIVATE ${CMAKE_SOURCE_DIR}/core/dsp)
target_compile_options(test_track_gain PRIVATE -Wall -Wextra)
add_test(NAME track_gain COMMAND test_track_gain)

# DSP: every combination of surround, head tracking, room and bypass.
add_executable(test_spatial_matrix ${CMAKE_SOURCE_DIR}/core/tests/test_spatial_matrix.cpp)
target_include_directories(test_spatial_matrix PRIVATE ${CMAKE_SOURCE_DIR}/core/dsp)
target_compile_options(test_spatial_matrix PRIVATE -Wall -Wextra)

add_test(NAME spatial_matrix COMMAND test_spatial_matrix)

# DSP: where each upmix channel is heard on headphones (ITD/ILD direction harness).
add_executable(test_binaural_direction ${CMAKE_SOURCE_DIR}/core/tests/test_binaural_direction.cpp)
target_include_directories(test_binaural_direction PRIVATE ${CMAKE_SOURCE_DIR}/core/dsp)
target_compile_options(test_binaural_direction PRIVATE -Wall -Wextra)

add_test(NAME binaural_direction COMMAND test_binaural_direction)

# DSP: the headphone bed handed to an external block renderer (fake renderer).
add_executable(test_external_bed ${CMAKE_SOURCE_DIR}/core/tests/test_external_bed.cpp)
target_include_directories(test_external_bed PRIVATE ${CMAKE_SOURCE_DIR}/core/dsp)
target_compile_options(test_external_bed PRIVATE -Wall -Wextra)

add_test(NAME external_bed COMMAND test_external_bed)

# DSP: the listening-test burst on one upmix channel.
add_executable(test_channel_probe ${CMAKE_SOURCE_DIR}/core/tests/test_channel_probe.cpp)
target_include_directories(test_channel_probe PRIVATE ${CMAKE_SOURCE_DIR}/core/dsp)
target_compile_options(test_channel_probe PRIVATE -Wall -Wextra)
add_test(NAME channel_probe COMMAND test_channel_probe)

# DSP: whole-factor decimation / interpolation for a bed renderer below the stream rate.
add_executable(test_integer_resampler ${CMAKE_SOURCE_DIR}/core/tests/test_integer_resampler.cpp)
target_include_directories(test_integer_resampler PRIVATE ${CMAKE_SOURCE_DIR}/core/dsp)
target_compile_options(test_integer_resampler PRIVATE -Wall -Wextra)
add_test(NAME integer_resampler COMMAND test_integer_resampler)

# DSP: parametric bands that flatten a measured response (headphone file import, bed diffuse field).
add_executable(test_parametric_fit ${CMAKE_SOURCE_DIR}/core/tests/test_parametric_fit.cpp)
target_include_directories(test_parametric_fit PRIVATE ${CMAKE_SOURCE_DIR}/core/dsp ${CMAKE_SOURCE_DIR}/core)
target_compile_options(test_parametric_fit PRIVATE -Wall -Wextra)
add_test(NAME parametric_fit COMMAND test_parametric_fit)

# Engine: AUSpatialMixer as the headphone bed renderer, offline (no device).
find_library(TEST_AudioToolbox_FRAMEWORK AudioToolbox REQUIRED)
add_executable(test_spatial_mixer_bed
  ${CMAKE_SOURCE_DIR}/engine/tests/test_spatial_mixer_bed.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/SpatialMixerBedRenderer.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/SpatialMixerDiffuseField.cpp)
target_include_directories(test_spatial_mixer_bed PRIVATE
  ${CMAKE_SOURCE_DIR}/engine/include ${CMAKE_SOURCE_DIR}/core ${CMAKE_SOURCE_DIR}/core/dsp ${CMAKE_SOURCE_DIR}/core/tests)
target_link_libraries(test_spatial_mixer_bed PRIVATE ${TEST_AudioToolbox_FRAMEWORK} "-framework CoreFoundation")
target_compile_options(test_spatial_mixer_bed PRIVATE -Wall -Wextra)
add_test(NAME spatial_mixer_bed COMMAND test_spatial_mixer_bed)
set_tests_properties(spatial_mixer_bed PROPERTIES TIMEOUT 180)

# The spatial matrix again, every chain rendering its headphone bed through AUSpatialMixer.
add_executable(test_spatial_matrix_spatial_mixer
  ${CMAKE_SOURCE_DIR}/core/tests/test_spatial_matrix.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/SpatialMixerBedRenderer.cpp)
target_compile_definitions(test_spatial_matrix_spatial_mixer PRIVATE ROOMCUT_MATRIX_SPATIAL_MIXER=1)
target_include_directories(test_spatial_matrix_spatial_mixer PRIVATE
  ${CMAKE_SOURCE_DIR}/engine/include ${CMAKE_SOURCE_DIR}/core ${CMAKE_SOURCE_DIR}/core/dsp)
target_link_libraries(test_spatial_matrix_spatial_mixer PRIVATE ${TEST_AudioToolbox_FRAMEWORK} "-framework CoreFoundation")
target_compile_options(test_spatial_matrix_spatial_mixer PRIVATE -Wall -Wextra)
add_test(NAME spatial_matrix_spatial_mixer COMMAND test_spatial_matrix_spatial_mixer)
set_tests_properties(spatial_matrix_spatial_mixer PROPERTIES TIMEOUT 300)

# DSP: stereo -> 5.1/7.1 upmix steering matrix — header-only.
add_executable(test_upmix ${CMAKE_SOURCE_DIR}/core/tests/test_upmix.cpp)
target_include_directories(test_upmix PRIVATE ${CMAKE_SOURCE_DIR}/core/dsp)
target_compile_options(test_upmix PRIVATE -Wall -Wextra)

add_test(NAME upmix COMMAND test_upmix)

# DSP: virtual room (image-source early reflections + FDN tail) — header-only.
add_executable(test_roomsim ${CMAKE_SOURCE_DIR}/core/tests/test_roomsim.cpp)
target_include_directories(test_roomsim PRIVATE ${CMAKE_SOURCE_DIR}/core/dsp)
target_compile_options(test_roomsim PRIVATE -Wall -Wextra)

add_test(NAME roomsim COMMAND test_roomsim)

add_executable(test_spatial ${CMAKE_SOURCE_DIR}/core/tests/test_spatial.cpp)
target_include_directories(test_spatial PRIVATE ${CMAKE_SOURCE_DIR}/core/dsp)
target_compile_options(test_spatial PRIVATE -Wall -Wextra)

add_test(NAME spatial COMMAND test_spatial)

# DSP: light single-knob compressor (Dialogue mode) — header-only, no deps.
add_executable(test_compressor ${CMAKE_SOURCE_DIR}/core/tests/test_compressor.cpp)
target_include_directories(test_compressor PRIVATE ${CMAKE_SOURCE_DIR}/core/dsp)
target_compile_options(test_compressor PRIVATE -Wall -Wextra)

add_test(NAME compressor COMMAND test_compressor)

# DSP: N-band parametric EQ — header-only, no deps.
add_executable(test_parametric ${CMAKE_SOURCE_DIR}/core/tests/test_parametric.cpp)
target_include_directories(test_parametric PRIVATE ${CMAKE_SOURCE_DIR}/core/dsp)
target_compile_options(test_parametric PRIVATE -Wall -Wextra)

add_test(NAME parametric COMMAND test_parametric)

add_executable(test_latency ${CMAKE_SOURCE_DIR}/core/tests/test_latency.cpp)
target_include_directories(test_latency PRIVATE
  ${CMAKE_SOURCE_DIR}/core/dsp ${CMAKE_SOURCE_DIR}/core ${CMAKE_SOURCE_DIR}/engine/include)
target_compile_options(test_latency PRIVATE -Wall -Wextra)
add_test(NAME latency COMMAND test_latency)

add_executable(test_dynamic_eq ${CMAKE_SOURCE_DIR}/core/tests/test_dynamic_eq.cpp)
target_include_directories(test_dynamic_eq PRIVATE ${CMAKE_SOURCE_DIR}/core/dsp)
target_compile_options(test_dynamic_eq PRIVATE -Wall -Wextra)
add_test(NAME dynamic_eq COMMAND test_dynamic_eq)

add_executable(test_analyzer ${CMAKE_SOURCE_DIR}/core/tests/test_analyzer.cpp)
target_include_directories(test_analyzer PRIVATE ${CMAKE_SOURCE_DIR}/core/dsp)
target_compile_options(test_analyzer PRIVATE -Wall -Wextra)

add_test(NAME analyzer COMMAND test_analyzer)

# DSP: full chain (preamp→HPF→EQ→spatial→comp→limiter, preset/bypass/crossfade).
add_executable(test_dsp_chain ${CMAKE_SOURCE_DIR}/core/tests/test_dsp_chain.cpp)
target_include_directories(test_dsp_chain PRIVATE ${CMAKE_SOURCE_DIR}/core/dsp)
target_compile_options(test_dsp_chain PRIVATE -Wall -Wextra)

add_test(NAME dsp_chain COMMAND test_dsp_chain)

add_executable(test_dsp_transitions ${CMAKE_SOURCE_DIR}/core/tests/test_dsp_transitions.cpp)
target_include_directories(test_dsp_transitions PRIVATE ${CMAKE_SOURCE_DIR}/core/dsp)
target_compile_options(test_dsp_transitions PRIVATE -Wall -Wextra)
add_test(NAME dsp_transitions COMMAND test_dsp_transitions)

add_executable(test_comparison ${CMAKE_SOURCE_DIR}/core/tests/test_comparison.cpp)
target_include_directories(test_comparison PRIVATE ${CMAKE_SOURCE_DIR}/core/dsp)
target_compile_options(test_comparison PRIVATE -Wall -Wextra)
add_test(NAME comparison COMMAND test_comparison)

# Presets: validator bounds enforcement + built-in preset sanity.
add_executable(test_presets ${CMAKE_SOURCE_DIR}/core/tests/test_presets.cpp)
target_include_directories(test_presets PRIVATE
  ${CMAKE_SOURCE_DIR}/core/dsp
  ${CMAKE_SOURCE_DIR}/core/presets)
target_compile_options(test_presets PRIVATE -Wall -Wextra)

add_test(NAME presets COMMAND test_presets)

# Phase 5: pure render-target policy (never Roomcut; default → saved → builtin).
# Links DeviceSelection.cpp, so it needs the CoreAudio framework on the host.
find_library(TEST_CoreAudio_FRAMEWORK CoreAudio REQUIRED)
find_library(TEST_CoreFoundation_FRAMEWORK CoreFoundation REQUIRED)
add_executable(test_device_policy
  ${CMAKE_SOURCE_DIR}/engine/tests/test_device_policy.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/DeviceSelection.cpp)
target_include_directories(test_device_policy PRIVATE
  ${CMAKE_SOURCE_DIR}/engine/include)
target_link_libraries(test_device_policy PRIVATE
  ${TEST_CoreAudio_FRAMEWORK} ${TEST_CoreFoundation_FRAMEWORK})
target_compile_options(test_device_policy PRIVATE -Wall -Wextra)

add_test(NAME device_policy COMMAND test_device_policy)

# Ring pacer + driver clock correction, simulated for hours.
add_executable(test_ring_pacer ${CMAKE_SOURCE_DIR}/engine/tests/test_ring_pacer.cpp)
target_include_directories(test_ring_pacer PRIVATE ${CMAKE_SOURCE_DIR}/engine/include)
target_compile_options(test_ring_pacer PRIVATE -Wall -Wextra)
add_test(NAME ring_pacer COMMAND test_ring_pacer)
set_tests_properties(ring_pacer PROPERTIES TIMEOUT 60)

# The HELLO sender check: the audit trailer of real Mach messages.
add_executable(test_driver_sender ${CMAKE_SOURCE_DIR}/engine/tests/test_driver_sender.cpp)
target_include_directories(test_driver_sender PRIVATE ${CMAKE_SOURCE_DIR}/engine/include)
target_link_libraries(test_driver_sender PRIVATE bsm)
target_compile_options(test_driver_sender PRIVATE -Wall -Wextra)
add_test(NAME driver_sender COMMAND test_driver_sender)
set_tests_properties(driver_sender PROPERTIES TIMEOUT 20)

# The driver's property model and clock, called directly with no coreaudiod and
# a stub transport (it must never reach a running engine).
add_executable(test_driver_model
  ${CMAKE_SOURCE_DIR}/core/tests/test_driver_model.c
  ${CMAKE_SOURCE_DIR}/driver/RoomcutHAL/src/RoomcutPlugIn.c
  ${CMAKE_SOURCE_DIR}/driver/RoomcutHAL/src/RoomcutProperties.c
  ${CMAKE_SOURCE_DIR}/driver/RoomcutHAL/src/RoomcutIO.c
  ${CMAKE_SOURCE_DIR}/driver/RoomcutHAL/src/RoomcutClients.c)
target_include_directories(test_driver_model PRIVATE ${CMAKE_SOURCE_DIR}/driver/RoomcutHAL/include)
target_link_libraries(test_driver_model PRIVATE roomcut_protocol Threads::Threads
  ${TEST_CoreAudio_FRAMEWORK} ${TEST_CoreFoundation_FRAMEWORK})
target_compile_options(test_driver_model PRIVATE -Wall -Wextra -Wno-unused-parameter)
add_test(NAME driver_model COMMAND test_driver_model)
set_tests_properties(driver_model PROPERTIES TIMEOUT 30)

# Volume ramp: per-sample linear interpolation eliminates zipper noise
# (ENGINE_AUDIT.md #6). Pure math — no CoreAudio/IPC.
add_executable(test_volume_ramp
  ${CMAKE_SOURCE_DIR}/engine/tests/test_volume_ramp.cpp)
target_include_directories(test_volume_ramp PRIVATE ${CMAKE_SOURCE_DIR}/core/dsp)
target_compile_options(test_volume_ramp PRIVATE -Wall -Wextra)

add_test(NAME volume_ramp COMMAND test_volume_ramp)

# The same complete render path used by the engine, without opening an audio device.
add_executable(test_render_pipeline ${CMAKE_SOURCE_DIR}/engine/tests/test_render_pipeline.cpp)
target_include_directories(test_render_pipeline PRIVATE
  ${CMAKE_SOURCE_DIR}/engine/include ${CMAKE_SOURCE_DIR}/core)
target_compile_options(test_render_pipeline PRIVATE -Wall -Wextra)
add_test(NAME render_pipeline COMMAND test_render_pipeline)

add_executable(test_realtime_params ${CMAKE_SOURCE_DIR}/engine/tests/test_realtime_params.cpp)
target_include_directories(test_realtime_params PRIVATE
  ${CMAKE_SOURCE_DIR}/engine/include ${CMAKE_SOURCE_DIR}/core)
target_link_libraries(test_realtime_params PRIVATE Threads::Threads)
target_compile_options(test_realtime_params PRIVATE -Wall -Wextra)
add_test(NAME realtime_params COMMAND test_realtime_params)

add_executable(test_analysis_tap
  ${CMAKE_SOURCE_DIR}/engine/tests/test_analysis_tap.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/AnalysisWorker.cpp)
target_include_directories(test_analysis_tap PRIVATE
  ${CMAKE_SOURCE_DIR}/engine/include ${CMAKE_SOURCE_DIR}/core)
target_link_libraries(test_analysis_tap PRIVATE Threads::Threads)
target_compile_options(test_analysis_tap PRIVATE -Wall -Wextra)
add_test(NAME analysis_tap COMMAND test_analysis_tap)

add_executable(test_render_gate ${CMAKE_SOURCE_DIR}/engine/tests/test_render_gate.cpp)
target_include_directories(test_render_gate PRIVATE ${CMAKE_SOURCE_DIR}/engine/include)
target_link_libraries(test_render_gate PRIVATE roomcut_protocol Threads::Threads)
target_compile_options(test_render_gate PRIVATE -Wall -Wextra)
add_test(NAME render_gate COMMAND test_render_gate)
set_tests_properties(analysis_tap render_gate PROPERTIES TIMEOUT 20)

add_executable(test_engine_state
  ${CMAKE_SOURCE_DIR}/engine/tests/test_engine_state.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/EngineState.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/EngineStateStore.cpp)
target_include_directories(test_engine_state PRIVATE
  ${CMAKE_SOURCE_DIR}/engine/include ${CMAKE_SOURCE_DIR}/core)
target_link_libraries(test_engine_state PRIVATE roomcut_protocol Threads::Threads)
target_compile_options(test_engine_state PRIVATE -Wall -Wextra)
add_test(NAME engine_state COMMAND test_engine_state)
set_tests_properties(engine_state PROPERTIES TIMEOUT 20)

add_executable(test_output_device
  ${CMAKE_SOURCE_DIR}/engine/tests/test_output_device.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/OutputDevice.cpp)
target_include_directories(test_output_device PRIVATE ${CMAKE_SOURCE_DIR}/engine/include)
target_link_libraries(test_output_device PRIVATE Threads::Threads)
target_compile_options(test_output_device PRIVATE -Wall -Wextra)
add_test(NAME output_device COMMAND test_output_device)

add_executable(test_device_volume
  ${CMAKE_SOURCE_DIR}/engine/tests/test_device_volume.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/DeviceVolume.cpp)
target_include_directories(test_device_volume PRIVATE ${CMAKE_SOURCE_DIR}/engine/include)
target_compile_options(test_device_volume PRIVATE -Wall -Wextra)
add_test(NAME device_volume COMMAND test_device_volume --malformed)

add_executable(test_device_services
  ${CMAKE_SOURCE_DIR}/engine/tests/test_device_services.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/AudioPropertyListener.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/DeviceWatcher.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/DeviceVolume.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/VolumeController.cpp)
target_include_directories(test_device_services PRIVATE ${CMAKE_SOURCE_DIR}/engine/include)
target_compile_options(test_device_services PRIVATE -Wall -Wextra -fblocks)
target_link_libraries(test_device_services PRIVATE roomcut_protocol Threads::Threads)
add_test(NAME device_services COMMAND test_device_services)
set_tests_properties(device_services PROPERTIES TIMEOUT 30)

add_executable(test_service_port
  ${CMAKE_SOURCE_DIR}/engine/tests/test_service_port.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/ServicePort.cpp)
target_include_directories(test_service_port PRIVATE ${CMAKE_SOURCE_DIR}/engine/include)
target_compile_options(test_service_port PRIVATE -Wall -Wextra)
add_test(NAME service_port COMMAND test_service_port)
set_tests_properties(service_port PROPERTIES TIMEOUT 30)

add_executable(test_engine_diagnostics
  ${CMAKE_SOURCE_DIR}/engine/tests/test_engine_diagnostics.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/EngineDiagnostics.cpp)
target_include_directories(test_engine_diagnostics PRIVATE
  ${CMAKE_SOURCE_DIR}/engine/include ${CMAKE_SOURCE_DIR}/core)
target_link_libraries(test_engine_diagnostics PRIVATE RoomcutCore)
target_compile_options(test_engine_diagnostics PRIVATE -Wall -Wextra)
add_test(NAME engine_diagnostics COMMAND test_engine_diagnostics)

add_executable(test_driver_feed ${CMAKE_SOURCE_DIR}/engine/tests/test_driver_feed.cpp)
target_include_directories(test_driver_feed PRIVATE ${CMAKE_SOURCE_DIR}/engine/include)
target_compile_options(test_driver_feed PRIVATE -Wall -Wextra)
add_test(NAME driver_feed COMMAND test_driver_feed)

add_executable(test_output_router ${CMAKE_SOURCE_DIR}/engine/tests/test_output_router.cpp)
target_include_directories(test_output_router PRIVATE ${CMAKE_SOURCE_DIR}/engine/include)
target_compile_options(test_output_router PRIVATE -Wall -Wextra)
add_test(NAME output_router COMMAND test_output_router)

add_executable(test_output_quarantine ${CMAKE_SOURCE_DIR}/engine/tests/test_output_quarantine.cpp)
target_include_directories(test_output_quarantine PRIVATE ${CMAKE_SOURCE_DIR}/engine/include)
target_compile_options(test_output_quarantine PRIVATE -Wall -Wextra)
add_test(NAME output_quarantine COMMAND test_output_quarantine)

add_executable(test_output_recovery ${CMAKE_SOURCE_DIR}/engine/tests/test_output_recovery.cpp)
target_include_directories(test_output_recovery PRIVATE ${CMAKE_SOURCE_DIR}/engine/include)
target_compile_options(test_output_recovery PRIVATE -Wall -Wextra)
add_test(NAME output_recovery COMMAND test_output_recovery)

add_executable(test_engine_commands
  ${CMAKE_SOURCE_DIR}/engine/tests/test_engine_commands.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/SoundCommands.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/EngineReplies.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/EngineState.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/EngineStateStore.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/Control.cpp
  ${CMAKE_SOURCE_DIR}/engine/src/Lifecycle.cpp)
target_include_directories(test_engine_commands PRIVATE ${CMAKE_SOURCE_DIR}/engine/include ${CMAKE_SOURCE_DIR}/core/dsp)
target_link_libraries(test_engine_commands PRIVATE RoomcutCore Threads::Threads)
target_compile_options(test_engine_commands PRIVATE -Wall -Wextra)
add_test(NAME engine_commands COMMAND test_engine_commands)
set_tests_properties(engine_commands PROPERTIES TIMEOUT 30)
set_tests_properties(output_device PROPERTIES TIMEOUT 20)
