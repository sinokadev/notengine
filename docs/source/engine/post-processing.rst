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
pass; :cpp:func:`knot::Renderer::clearPostProcessShaders` removes all registered
single-shader passes (custom passes are left intact).

Custom multi-pass effects
-------------------------

Effects that need their own framebuffers, resolution changes, blend modes, or
several draw calls can implement :cpp:class:`knot::IPostProcessPass` and register
it with :cpp:func:`knot::Renderer::addPostProcessPass`:

.. code-block:: cpp

   class DualKawaseBlur final : public knot::IPostProcessPass {
   public:
       void onResize(int width, int height) override {
           // (Re)allocate half- and quarter-resolution targets.
       }
       void onShutdown() override {
           // Delete pass-owned textures and framebuffers.
       }
       void execute(const knot::PostProcessContext& ctx) override {
           // Render into ctx.targetFBO, reading ctx.inputColorTex and the
           // original scene textures. ctx.drawFullscreenQuad() draws the
           // engine-owned quad with the currently bound shader.
       }
   };

   knot::Renderer::get().addPostProcessPass(
       std::make_unique<DualKawaseBlur>(), knot::PostProcessStage::PreTonemap);

Custom passes are interleaved with single-shader passes in registration order
within their stage. ``PreTonemap`` passes see linear HDR color and run before
ACES tone mapping; ``PostTonemap`` passes see gamma-encoded LDR color.

The context provides:

.. list-table::
   :header-rows: 1

   * - Field
     - Meaning
   * - ``inputColorTex``
     - Previous pass output, or the original scene color for the first pass
   * - ``sceneColorTex``
     - Original linear HDR scene color, unaffected by post-processing
   * - ``sceneDepthTex``
     - Original scene depth
   * - ``gNormalDepthTex`` / ``gAlbedoTex``
     - G-Buffer textures when available, otherwise ``0``
   * - ``resolution`` / ``texelSize``
     - Output size and its reciprocal
   * - ``targetFBO``
     - Framebuffer the pass must render its final result into
   * - ``quadVAO`` / ``drawFullscreenQuad``
     - Engine-owned full-screen quad VAO and draw helper

The renderer binds ``targetFBO``, restores a full-resolution viewport, and
disables blending, depth testing, culling, and framebuffer sRGB before and after
every pass. This isolates passes from any GL state they change internally.
:cpp:func:`knot::Renderer::addPostProcessPass` calls ``onResize`` immediately when
the current frame size is known, and the renderer calls ``onResize`` for every
registered custom pass when the framebuffer is resized. ``onShutdown`` runs when
the pass is removed or the renderer shuts down.

Ready-made post-processing effects
----------------------------------

The engine provides these ready-made effects:

* **FXAA** is a single-pass shader located at ``shaders/post/fxaa.frag``.
  ``Engine::init`` creates and registers this pass automatically; applications
  do not need to load or register it themselves.
  It uses the current pass input and ``u_TexelSize``.

Bloom and height fog are implemented by the renderer itself rather than as
standalone passes registered through :cpp:func:`knot::Renderer::addPostProcessShader`,
so they do not live in ``shaders/post/``. That directory is reserved for effects
that are currently implemented as a single post-processing pass through the public
post-process API.

The window and renderer disable multisampling; the FXAA pass is registered by
``Engine::init`` and runs in the same order as other registered passes.

.. note::

   This feature is still under development. The built-in effects and the custom
   multi-pass API work, but the high-level convenience API (for example
   ``knot::post::enableFxaa()``) is still being refined.