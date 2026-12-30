Custom shaders and uniform reference
====================================

You can attach custom OpenGL shaders to scene objects through
:cpp:class:`knot::Material` (or a subclass that overrides ``bind()``) and to the
post-processing pipeline through :cpp:func:`knot::Renderer::addPostProcessShader`.
Uniforms are cached by name and silently skipped when a shader does not declare
them, so you only need to declare the uniforms your shader actually uses.

Custom ``Shader`` setters
-------------------------

:cpp:class:`knot::Shader` provides ``set(name, value)`` overloads for:

- ``bool``
- ``int`` / ``unsigned int``
- ``float``
- ``glm::vec2`` / ``glm::vec3`` / ``glm::vec4``
- ``glm::ivec2`` / ``glm::ivec3`` / ``glm::ivec4``
- ``glm::mat3`` / ``glm::mat4``

Use :cpp:func:`knot::Shader::hasUniform` to check whether a linked program
exposes an active uniform before binding optional textures or setting derived
values.

Sending custom uniforms from the main loop
------------------------------------------

For custom mesh shaders (used with :cpp:class:`knot::Material`,
:cpp:class:`knot::TextureMaterial`, or :cpp:class:`knot::PbrMaterial`), store
custom uniforms and textures directly on the material or attach a callback.
They are applied automatically every time ``Material::bind()`` runs during
``renderScene()``, ``renderSingle()``, ``renderObject()``, and
``renderInstanced()``.

.. code-block:: cpp

   auto source = std::make_shared<knot::ShaderSource>("shaders/alpha.vert", "shaders/custom.frag");
   auto customShader = knot::ShaderManager::get().createShader(source, "custom_effect");
   auto material = std::make_shared<knot::Material>(customShader);

   auto noiseTex = knot::Texture::fromFile("assets/noise.png");
   material->setTexture("uNoiseTex", noiseTex);
   material->setUniform("uTint", glm::vec3(1.0f, 0.4f, 0.2f));
   material->setUniformCallback([&](knot::Shader& shader) {
       shader.set("uPulse", pulseValue);
   });

   // Main loop: update any custom uniform before rendering.
   while (window.isOpen()) {
       material->setUniform("uDissolve", dissolve);
       renderer.renderScene(scene, aspectRatio);
   }

Supported methods on :cpp:class:`knot::Material`:

- ``setUniform(name, value)`` / ``removeUniform(name)`` / ``clearUniforms()`` / ``hasUniform(name)`` / ``getUniformCount()``
- ``setTexture(name, std::shared_ptr<Texture>, preferredUnit = -1)`` / ``removeTexture(name)`` / ``clearTextures()``
- ``setUniformCallback(callback)``

``Material::setUniform`` accepts the same types as ``Shader::set``. When
``preferredUnit`` is negative, ``TextureManager`` assigns a collision-free
texture unit automatically (using slots ``0..4``, overflowing to ``20..31``
without touching engine-reserved units ``5..19``).

Scene shader uniforms
---------------------

The renderer uploads the following uniforms automatically for scene shaders
drawn through ``renderScene()``, ``renderSingle()``, ``renderObject()``, and
``renderInstanced()``.

Transform, camera, and draw mode
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

.. list-table::
   :header-rows: 1

   * - Uniform
     - Type
     - Description
   * - ``model``
     - ``mat4``
     - Object-to-world matrix (non-instanced draws only)
   * - ``normalMatrix``
     - ``mat3``
     - ``mat3(transpose(inverse(model)))`` (non-instanced draws only)
   * - ``view``
     - ``mat4``
     - Active camera view matrix
   * - ``projection``
     - ``mat4``
     - Active camera projection matrix
   * - ``viewProjection``
     - ``mat4``
     - ``projection * view``
   * - ``invView``
     - ``mat4``
     - Inverse of ``view``
   * - ``invProjection``
     - ``mat4``
     - Inverse of ``projection``
   * - ``invViewProjection``
     - ``mat4``
     - Inverse of ``viewProjection``
   * - ``cameraPos``
     - ``vec3``
     - World-space camera position
   * - ``cameraFront`` / ``cameraRight`` / ``cameraUp``
     - ``vec3``
     - Camera world-space basis vectors
   * - ``nearPlane`` / ``farPlane``
     - ``float``
     - Camera clipping plane distances
   * - ``orthographicProjection``
     - ``bool``
     - ``true`` when the active camera uses orthographic projection
   * - ``isInstanced``
     - ``bool``
     - ``true`` during instanced draws (use vertex attribute ``location = 4``)
   * - ``reflectionProbeCapture``
     - ``bool``
     - ``true`` while capturing a reflection probe cubemap
   * - ``alphaPass``
     - ``int``
     - Optional opt-in pass selector: ``0`` all, ``1`` opaque, ``2`` translucent

Viewport and timing
^^^^^^^^^^^^^^^^^^^

.. list-table::
   :header-rows: 1

   * - Uniform
     - Type
     - Description
   * - ``resolution``
     - ``vec2``
     - Internal render target width and height in pixels
   * - ``texelSize``
     - ``vec2``
     - Reciprocal of ``resolution``
   * - ``aspectRatio``
     - ``float``
     - Active camera aspect ratio
   * - ``time``
     - ``float``
     - Elapsed time in seconds accumulated across frames
   * - ``deltaTime``
     - ``float``
     - Current frame delta time in seconds
   * - ``frameCount``
     - ``int``
     - Monotonically increasing frame counter

Lighting, environment, and fog
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

Uploaded by ``renderObjects()`` (per scene pass):

.. list-table::
   :header-rows: 1

   * - Uniform
     - Type
     - Unit / Notes
   * - ``dirLight.direction`` / ``ambient`` / ``diffuse`` / ``specular``
     - ``vec3``
     - Primary directional light (zeroed when unavailable)
   * - ``hasDirLight``
     - ``bool``
     - ``true`` when an active directional light exists
   * - ``dirLightIntensity``
     - ``float``
     - Primary directional light intensity
   * - ``dirLightColor``
     - ``vec3``
     - Primary directional light diffuse color
   * - ``activePointLightCount``
     - ``int``
     - Number of point lights in SSBO binding ``0`` (``pointLights[]``)
   * - ``ambientIntensity``
     - ``float``
     - Global ambient IBL multiplier
   * - ``skyIblIntensity``
     - ``float``
     - Skybox IBL intensity multiplier
   * - ``maxReflectionLOD``
     - ``float``
     - Maximum mip level for ``prefilterMap``
   * - ``exposure``
     - ``float``
     - Current exposure (adapted when auto-exposure is active)
   * - ``fogEnabled``
     - ``bool``
     - Whether exponential height fog is enabled
   * - ``fogColor`` / ``fogSunColor``
     - ``vec3``
     - Linear fog scattering and sun in-scattering colors
   * - ``fogDensity`` / ``fogHeight`` / ``fogHeightFalloff`` / ``maxFogDistance``
     - ``float``
     - Height fog parameters
   * - ``irradianceMap``
     - ``samplerCube``
     - Texture unit ``8``
   * - ``prefilterMap``
     - ``samplerCube``
     - Texture unit ``9``
   * - ``brdfLUT``
     - ``sampler2D``
     - Texture unit ``10``
   * - ``skyboxMap``
     - ``samplerCube``
     - Texture unit ``19`` (bound only when declared in shader)

Shadows and screen-space effects
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

.. list-table::
   :header-rows: 1

   * - Uniform
     - Type
     - Unit / Notes
   * - ``ssgiMap``
     - ``sampler2D``
     - Texture unit ``5`` (with ``ssgiEnabled``, ``ssgiRadiancePass``, ``ssgiIntensity``)
   * - ``csmShadowMapRaw``
     - ``sampler2DArray``
     - Texture unit ``6``
   * - ``ssgiNormalDepth``
     - ``sampler2D``
     - Texture unit ``7``
   * - ``csmShadowMap``
     - ``sampler2DArrayShadow``
     - Texture unit ``11``
   * - ``pointShadowMap``
     - ``samplerCubeArrayShadow``
     - Texture unit ``12``
   * - ``ssaoMap``
     - ``sampler2D``
     - Texture unit ``13`` (with ``ssaoEnabled``)
   * - ``reflectionProbeIrradianceMap``
     - ``samplerCube``
     - Texture unit ``14``
   * - ``reflectionProbePrefilterMap``
     - ``samplerCube``
     - Texture unit ``15`` (with ``reflectionProbeEnabled``, ``reflectionProbeIntensity``, ``reflectionProbePosition``, ``reflectionProbeBoundsMin``, ``reflectionProbeBoundsMax``)
   * - ``legacyShadowMap`` / ``legacyShadowMapRaw``
     - ``sampler2DShadow`` / ``sampler2D``
     - Texture units ``16`` and ``17``
   * - ``ssrMap``
     - ``sampler2D``
     - Texture unit ``18`` (with ``ssrEnabled``, ``ssrIntensity``)
   * - ``shadowsEnabled`` / ``csmEnabled`` / ``pcssEnabled``
     - ``bool``
     - Shadow pipeline toggles
   * - ``pointShadowCount`` / ``dirShadowCascadeCount`` / ``shadowPCFSteps`` / ``pcssBlockerSamples`` / ``pcssPCFSamples``
     - ``int``
     - Shadow sampling counts
   * - ``dirShadowBias`` / ``dirShadowSlopeBias`` / ``pointShadowBias`` / ``pointShadowSlopeBias`` / ``pcssLightWorldSize``
     - ``float``
     - Shadow bias and PCSS emitter size
   * - ``dirLightSpaceMatrix[4]`` / ``legacyDirLightSpaceMatrix`` / ``csmViewMatrix``
     - ``mat4``
     - Directional shadow projection matrices
   * - ``dirShadowCascadeSplits[4]`` / ``dirShadowCascadeNear[4]`` / ``dirShadowCascadeFar[4]`` / ``dirShadowCascadeWidth[4]`` / ``dirShadowNearPlane`` / ``dirShadowFarPlane`` / ``dirShadowFrustumWidth``
     - ``float``
     - Cascade range and frustum dimensions

Texture units ``0`` through ``4`` are reserved for material maps
(``PbrMaterial`` / ``TextureMaterial``) and custom ``Material::bind()``
implementations.

Post-processing shader uniforms
-------------------------------

Single-shader post-processing passes registered with
:cpp:func:`knot::Renderer::addPostProcessShader` or
:cpp:func:`knot::Renderer::addPostTonemapShader` automatically receive:

- **Bound after** ``PostProcessSetup``:
  ``u_InputTex`` (unit ``0``), ``u_SceneColorTex`` (unit ``1``),
  ``u_SceneDepthTex`` (unit ``2``), ``u_Resolution`` (``vec2``),
  ``u_TexelSize`` (``vec2``).
- **Bound before** ``PostProcessSetup`` (overridable by the callback):
  ``u_Time``, ``u_DeltaTime``, ``u_FrameCount``, ``u_AspectRatio``,
  ``u_NearPlane``, ``u_FarPlane``, ``u_CameraPos``, ``u_CameraFront``,
  ``u_ViewMatrix``, ``u_ProjectionMatrix``, ``u_InvViewMatrix``,
  ``u_InvProjectionMatrix``, ``u_InvViewProjectionMatrix``,
  ``u_SunDirection``, ``u_SunColor``, ``u_Exposure``,
  ``u_OrthographicProjection``, and optional ``u_NormalDepthTex`` (unit ``3``,
  bound only when declared by the shader and a pre-pass texture exists).
