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
framebuffer resolution. Additional frame, camera, and environment uniforms
(``u_Time``, ``u_DeltaTime``, ``u_FrameCount``, ``u_ViewMatrix``,
``u_InvViewProjectionMatrix``, ``u_SunDirection``, ``u_SunColor``,
``u_Exposure``, and optional ``u_NormalDepthTex`` on unit 3) are populated
before the callback so it can override them if needed; see
:doc:`custom-shaders` for the complete list.
:cpp:func:`knot::Renderer::removePostProcessShader` removes the first matching
pass; :cpp:func:`knot::Renderer::clearPostProcessShaders` removes all registered
single-shader passes (custom passes are left intact).

High-level effect helpers
-------------------------

Including ``<knot/post.h>`` exposes the ``knot::post`` namespace, which loads and
registers the built-in effects without any shader or framebuffer boilerplate.
Each effect has an ``enable*``/``disable*`` pair and an options structure. Calling
``enable*`` again updates the existing pass instead of adding a duplicate.

.. code-block:: cpp

   #include <knot/post.h>

   knot::post::BloomOptions bloom;
   bloom.threshold = 1.2f;
   bloom.intensity = 0.08f;

   knot::post::enableBloom(bloom);
   knot::post::enableFxaa();
   knot::post::enableVignette();

   // Later, adjust or remove effects without rebuilding the pipeline.
   knot::post::GodRaysOptions rays;
   rays.exposure = 0.8f;
   knot::post::enableGodRays(rays);

   knot::post::disableFxaa();

``enableBloom()`` uses the multi-pass :cpp:class:`knot::post::BloomPass` and runs
before tone mapping. ``enableGodRays()`` also runs before tone mapping and
automatically derives the sun position, color, and visibility from the active
scene camera and its primary directional light. ``enableFxaa()`` and
``enableVignette()`` run after tone mapping. FXAA is no longer registered
implicitly by ``Engine::init``; applications that relied on the previous default
must call ``enableFxaa()``.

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
   * - ``viewMatrix`` / ``projectionMatrix``
     - Active camera matrices for the current framebuffer aspect ratio
   * - ``cameraPosition`` / ``farPlane``
     - Active camera world position and far clipping distance
   * - ``sunDirection`` / ``sunColor``
     - Direction toward and diffuse color of the primary directional light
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

The engine provides these effects through the ``knot::post`` helpers:

.. list-table::
   :header-rows: 1

   * - Effect
     - Stage
     - Helper
     - Implementation
   * - Mip-chain bloom
     - ``PreTonemap``
     - ``enableBloom()`` / ``disableBloom()``
     - ``knot::post::BloomPass`` (multi-pass, shrunk mip chain)
   * - Screen-space god rays
     - ``PreTonemap``
     - ``enableGodRays()`` / ``disableGodRays()``
     - ``shaders/post/godrays.frag``
   * - FXAA
     - ``PostTonemap``
     - ``enableFxaa()`` / ``disableFxaa()``
     - ``shaders/post/fxaa.frag``
   * - Vignette
     - ``PostTonemap``
     - ``enableVignette()`` / ``disableVignette()``
     - ``shaders/post/vignette.frag``

``shaders/post/`` is reserved for effects that are implemented as a single pass
through the public post-processing API. Effects that need their own render
targets or a multi-pass pipeline, such as the bloom mip chain and the renderer's
height fog pass, keep their shaders alongside the other renderer shaders in
``shaders/``.

The window and renderer disable multisampling. FXAA must be enabled explicitly
with ``knot::post::enableFxaa()``; it is not registered by ``Engine::init``.

.. note::

   ``Renderer::addPostProcessShader`` and ``Renderer::addPostProcessPass`` remain
   available for custom shaders and pass implementations. The ``knot::post``
   helpers are a convenience layer on top of them.