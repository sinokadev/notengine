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
