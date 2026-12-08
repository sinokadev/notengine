Engine settings
===============

Configuration is split into startup initialization settings
(:cpp:struct:`knot::EngineConfig`) and dynamic per-frame/per-event settings
(:cpp:struct:`knot::RuntimeSettings`). Both are process-wide singletons:
running multiple :cpp:class:`knot::Engine` instances with separate settings in
one process is not supported.

Startup configuration (:cpp:struct:`EngineConfig <knot::EngineConfig>`)
-----------------------------------------------------------------------

Populate a :cpp:struct:`knot::EngineConfig` instance and pass it to
:cpp:func:`knot::Engine::init` before entering the main loop. :cpp:func:`Engine::init() <knot::Engine::init>`
validates the configuration, stores it in the read-only global singleton
(:cpp:var:`knot::engine_config` / :cpp:func:`knot::getEngineConfig`), and uses
it when creating renderer shadow targets and subsystem limits. Mutating the
caller's copy after :cpp:func:`Engine::init() <knot::Engine::init>` has no effect on the running engine.

.. doxygenstruct:: knot::EngineConfig
   :members:

.. doxygenfunction:: knot::validateEngineConfig

.. doxygenfunction:: knot::getEngineConfig

.. doxygenvariable:: knot::engine_config

Runtime settings (:cpp:struct:`RuntimeSettings <knot::RuntimeSettings>`)
--------------------------------------------------------------------------

:cpp:var:`knot::runtime_settings` holds options that do not require GPU
resource reallocation and can be modified freely during execution. Changes take
effect on the next frame (renderer passes) or the next input event
(:cpp:member:`is_colemak <knot::RuntimeSettings::is_colemak>`).

.. doxygenstruct:: knot::RuntimeSettings
   :members:

.. doxygenvariable:: knot::runtime_settings

Field classification reference
------------------------------

- **Startup only (:cpp:struct:`EngineConfig <knot::EngineConfig>`):**
  :cpp:member:`camera_near_plane <knot::EngineConfig::camera_near_plane>`,
  :cpp:member:`camera_far_plane <knot::EngineConfig::camera_far_plane>`,
  :cpp:member:`particle_max_delta_time <knot::EngineConfig::particle_max_delta_time>`,
  :cpp:member:`particle_max_substep <knot::EngineConfig::particle_max_substep>`,
  :cpp:member:`particle_min_count <knot::EngineConfig::particle_min_count>`,
  :cpp:member:`particle_max_count <knot::EngineConfig::particle_max_count>`,
  :cpp:member:`renderer_instance_threshold <knot::EngineConfig::renderer_instance_threshold>`,
  :cpp:member:`renderer_max_point_shadows <knot::EngineConfig::renderer_max_point_shadows>`,
  :cpp:member:`renderer_min_point_shadow_contribution <knot::EngineConfig::renderer_min_point_shadow_contribution>`,
  :cpp:member:`renderer_particle_max_stretch <knot::EngineConfig::renderer_particle_max_stretch>`,
  :cpp:member:`post_process_input_texture_unit <knot::EngineConfig::post_process_input_texture_unit>`,
  :cpp:member:`post_process_scene_color_texture_unit <knot::EngineConfig::post_process_scene_color_texture_unit>`,
  :cpp:member:`post_process_scene_depth_texture_unit <knot::EngineConfig::post_process_scene_depth_texture_unit>`,
  :cpp:member:`dir_shadow_res <knot::EngineConfig::dir_shadow_res>`,
  :cpp:member:`point_shadow_res <knot::EngineConfig::point_shadow_res>`.
  These govern initial GPU texture/target allocation, compile-time shader
  contracts, or startup subsystem bounds.
- **Dynamic runtime (:cpp:struct:`RuntimeSettings <knot::RuntimeSettings>`):**
  :cpp:member:`skymap <knot::RuntimeSettings::skymap>`,
  :cpp:member:`is_colemak <knot::RuntimeSettings::is_colemak>`,
  :cpp:member:`shadow <knot::RuntimeSettings::shadow>`,
  :cpp:member:`ssao <knot::RuntimeSettings::ssao>`,
  :cpp:member:`ssgi <knot::RuntimeSettings::ssgi>`,
  :cpp:member:`ssgi_debug_view <knot::RuntimeSettings::ssgi_debug_view>`,
  :cpp:member:`ssgi_intensity <knot::RuntimeSettings::ssgi_intensity>`,
  :cpp:member:`ssgi_radius <knot::RuntimeSettings::ssgi_radius>`,
  :cpp:member:`reflection_probe <knot::RuntimeSettings::reflection_probe>`,
  :cpp:member:`ambient <knot::RuntimeSettings::ambient>`,
  :cpp:member:`dir_shadow_bias <knot::RuntimeSettings::dir_shadow_bias>`,
  :cpp:member:`dir_shadow_slope_bias <knot::RuntimeSettings::dir_shadow_slope_bias>`,
  :cpp:member:`dir_shadow_frustum_width <knot::RuntimeSettings::dir_shadow_frustum_width>`,
  :cpp:member:`point_shadow_bias <knot::RuntimeSettings::point_shadow_bias>`,
  :cpp:member:`point_shadow_slope_bias <knot::RuntimeSettings::point_shadow_slope_bias>`,
  :cpp:member:`shadow_pcf_steps <knot::RuntimeSettings::shadow_pcf_steps>`,
  :cpp:member:`pcss <knot::RuntimeSettings::pcss>`,
  :cpp:member:`pcss_light_size <knot::RuntimeSettings::pcss_light_size>`,
  :cpp:member:`pcss_blocker_samples <knot::RuntimeSettings::pcss_blocker_samples>`,
  :cpp:member:`pcss_pcf_samples <knot::RuntimeSettings::pcss_pcf_samples>`.
  These only toggle passes or update shader uniforms / projection matrices
  without reallocating GPU storage.

Deprecated aliases
------------------

:cpp:type:`knot::EngineSettings`, :cpp:var:`knot::engine_settings`, and
:cpp:var:`knot::s` are deprecated aliases for :cpp:struct:`knot::RuntimeSettings`
and :cpp:var:`knot::runtime_settings`, and are scheduled for removal in
``0.3.0``.

.. doxygentypedef:: knot::EngineSettings

.. doxygenvariable:: knot::engine_settings

.. doxygenvariable:: knot::s

The generated ``knot/version.h`` header provides the major, minor, patch, and
combined version macros at build time.
