Instanced rendering
===================

The renderer automatically batches objects that share the same
:cpp:class:`knot::Model`. In each render pass, it groups objects by the
identity of their shared ``Model`` resource and keeps a separate world
transform for every object. When a group reaches
:cpp:member:`EngineConfig::renderer_instance_threshold <knot::EngineConfig::renderer_instance_threshold>`, each sub-mesh in that model
is rendered with an instanced draw; smaller groups are rendered one object at
a time.

The default threshold is ``4`` (four or more objects). Set
:cpp:member:`renderer_instance_threshold <knot::EngineConfig::renderer_instance_threshold>` on the :cpp:struct:`knot::EngineConfig` passed to
:cpp:func:`knot::Engine::init` to adjust it; the field is documented as
:cpp:member:`knot::EngineConfig::renderer_instance_threshold`. See
:doc:`Engine settings <../api/engine-settings>` for the available settings.
Instancing is an automatic renderer optimization; objects do not need a
separate instancing component or API call.

Grouping is based on sharing the same ``Model`` object, not on matching model
names, geometry, or materials. Objects that load or construct separate
``Model`` resources are not grouped together, even if those resources contain
identical meshes. In the main and screen-space passes, only camera-visible
objects count toward a group. Shadow passes build their own groups from scene
objects, so their group sizes can differ.

The renderer also sorts blended sub-mesh draws back-to-front and draws those
individually; opaque geometry is where the main-pass instanced draw is used.
