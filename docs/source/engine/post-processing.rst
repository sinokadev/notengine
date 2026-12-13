Post-processing
===============

Register full-screen shaders with
:cpp:func:`knot::Renderer::addPostProcessShader`. Passes run in registration
order after the scene has rendered. If no passes are registered, the renderer
uses its pass-through shader to copy the scene to the output framebuffer.

Each pass receives these standard uniforms and textures:

.. list-table::
   :header-rows: 1

   * - Uniform
     - Meaning
     - Texture unit
   * - ``u_InputTex``
     - Previous pass output (or the original scene color for the first pass)
     - 0
   * - ``u_SceneColorTex``
     - Original scene color, unchanged by post-processing
     - 1
   * - ``u_SceneDepthTex``
     - Original scene depth
     - 2
   * - ``u_Resolution``
     - Framebuffer width and height as a ``vec2``
     - N/A
   * - ``u_TexelSize``
     - Inverse framebuffer width and height as a ``vec2``
     - N/A

Use the optional :cpp:type:`knot::Renderer::PostProcessSetup` callback to set
pass-specific uniforms and bind additional textures on units 3 and above. The
callback also receives the original scene color/depth texture IDs and
framebuffer resolution.
:cpp:func:`knot::Renderer::removePostProcessShader` removes the first matching
pass; :cpp:func:`knot::Renderer::clearPostProcessShaders` removes the entire
chain.

Ready-made post-processing effects
----------------------------------

The engine provides these ready-made effects:

* **FXAA** is a single-pass shader located at ``shaders/post/fxaa.frag``.
  ``Engine::init`` creates and registers this pass automatically; applications
  do not need to load or register it themselves.
  It uses the current pass input and ``u_TexelSize``.
* **Bloom** is built into the renderer's linear-HDR post-processing stage using
  a physically based mip-chain pipeline (``shaders/bloom_extract.frag``,
  ``shaders/bloom_downsample.frag``, ``shaders/bloom_upsample.frag``,
  and ``shaders/bloom_composite.frag``). Configure it at runtime through
  :cpp:var:`knot::runtime_settings` (``bloom``, ``bloom_threshold``,
  ``bloom_soft_knee``, ``bloom_intensity``, and ``bloom_filter_radius``).
  The ``bloom_demo`` target demonstrates the scene setup and runtime toggle.

Bloom and height fog are implemented by the renderer itself rather than as
standalone passes registered through :cpp:func:`knot::Renderer::addPostProcessShader`,
so they do not live in ``shaders/post/``. That directory is reserved for effects
that are currently implemented as a single post-processing pass through the public
post-process API.

The window and renderer disable multisampling; the FXAA pass is registered by
``Engine::init`` and runs in the same order as other registered passes.

.. note::

   This feature is still under development. The built-in effects work, but the
   public post-processing API is still being refined. The API will be improved
   in a future update to make adding custom post-processing effects easier.

.. dropdown:: View full code for bloom_demo.cpp
   :icon: code

   .. literalinclude:: ../../../demo/bloom_demo.cpp
      :language: cpp
      :caption: demo/bloom_demo.cpp
