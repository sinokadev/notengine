# Directional PCSS

## Current projection and settings

The directional shadow map uses an orthographic projection with a 30 world-unit width, near plane 0.1, far plane 30, and the configured `dir_shadow_res` resolution. The shadow depth texture is `DEPTH_COMPONENT24`; the comparison view uses a lit border and the raw texture view is used for blocker taps.

For compatibility, `EngineSettings::pcss_light_size` remains a fraction of the 30-unit frustum width. The renderer converts it to world-space emitter width before uploading `pcssLightWorldSize`. Thus the existing default `0.005` continues to mean a 0.15-unit virtual emitter. The PCSS demo reports that converted world-space width. Blocker and filter sample counts still use the existing settings and remain clamped to 4–64. PCF mode and point-shadow code are unchanged.

## PCSS equations

The normalized shadow depth is converted back to light-view distance:

```text
receiverDistance = near + currentDepth * (far - near)
blockerDistance  = near + averageBlockerDepth * (far - near)
```

The blocker search footprint uses the orthographic map's receiver-distance relation, then converts world units to UV units:

```text
searchWorld = emitterWorldWidth * (receiverDistance - near) / receiverDistance
searchUV    = searchWorld / frustumWidth
```

It is bounded to half the map width and at least half a shadow texel so the finite-resolution search remains sampleable. Samples outside the map are excluded; an empty blocker set returns fully lit without running filter taps.

The contact-hardening filter radius follows the requested directional PCSS relation:

```text
penumbraWorld = emitterWorldWidth * max(receiverDistance - blockerDistance, 0) / blockerDistance
penumbraUV    = penumbraWorld / frustumWidth
```

The radius is bounded by half the map width. Sub-half-texel penumbrae use one center comparison, keeping contact shadows crisp. Larger penumbrae use the configured Vogel-disk PCF sample count.

## Receiver-plane depth

The receiver depth gradient is estimated from screen derivatives and bounded in UV slope. Every filter tap uses the receiver-plane depth change for its UV offset, with the correction limited to the existing normal/slope bias budget. Blocker taps use that same adjusted receiver depth for classification, while the blocker mean remains in the original light-space depth coordinate required by the penumbra equation.

## Limits

The directional light is represented by a fixed orthographic shadow frustum centered around the origin and a fixed near/far range. This is not a camera-fitted or cascaded shadow map. The current interleaved-gradient rotation is spatially stable and adds no history buffer; temporal filtering was not introduced. Visual validation on a running GL context is still required for acne/leak trade-offs at scene extremes.
