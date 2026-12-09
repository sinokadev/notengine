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

* **FXAA** is a single-pass shader. Load ``fxaa.frag`` and register it with
  :cpp:func:`knot::Renderer::addPostProcessShader`, just like any other
  post-processing shader. ``Engine::init`` creates and registers this pass
  automatically; applications do not need to load or register it themselves.
  It uses the current pass input and ``u_TexelSize``.
* **Bloom** is provided as shader files and assembled using the regular
  post-processing API. Create shaders from ``bloom_extract.frag``,
  ``bloom_blur.frag``, and ``bloom_composite.frag`` with
  :cpp:class:`knot::ShaderManager`, then register the extraction, alternating
  horizontal/vertical blur, and composite passes in that order using
  :cpp:func:`knot::Renderer::addPostProcessShader`. The ``bloom_demo`` target
  contains a complete setup, including the per-pass uniforms.

The window and renderer disable multisampling; the FXAA pass is registered by
``Engine::init`` and runs in the same order as other registered passes.

.. note::

   This feature is still under development. The current effects work, but
   configuring effects such as Bloom requires registering several passes
   manually. The API will be improved in a future update to make ready-made
   post-processing effects easier to use.

.. dropdown:: View full code for bloom_demo.cpp
   :icon: code

   .. literalinclude:: ../../../demo/bloom_demo.cpp
      :language: cpp
      :caption: demo/bloom_demo.cpp
