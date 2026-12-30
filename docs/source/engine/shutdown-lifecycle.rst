Shutdown lifecycle
==================

.. include:: ../_includes/wip-warning.inc

Order of shutdown
-----------------

When :cpp:func:`knot::Engine::run` exits (or when :cpp:func:`knot::Engine::shutdown`
is called directly), the engine tears down subsystems in the following order:

1. Active :cpp:class:`knot::Scene` resources (``scene->shutdown()``).
2. :cpp:class:`knot::Renderer`, :cpp:class:`knot::ShaderManager`, debug UI, and loading splash.
3. :cpp:class:`knot::Audio` (``Audio::get().shutdown()``).
4. Event/render/startup callbacks and scheduled timers.
5. The application :cpp:class:`knot::Window` and OpenGL context.

Calling :cpp:func:`knot::Engine::shutdown` or :cpp:func:`knot::Audio::shutdown`
more than once, or when the subsystem was never initialized, is safe and has no
effect.

Standalone audio shutdown
-------------------------

Always call :cpp:func:`knot::Audio::shutdown` explicitly before ``main()``
returns whenever ``Audio`` is used without :cpp:func:`knot::Engine::shutdown`.
Even when using ``Engine``, calling ``audio.shutdown()`` after
:cpp:func:`knot::Engine::run` makes ownership explicit.

.. warning::

   Leaving the OpenAL device open until process exit can crash during shared
   library teardown (``_dl_fini``) on Linux with OpenAL Soft and PulseAudio,
   aborting with ``corrupted size vs. prev_size`` inside
   ``PulseMainloop::~PulseMainloop()`` while the PulseAudio background thread
   is still active.

.. code-block:: cpp

   knot::Audio& audio = knot::Audio::get();
   if (audio.init()) {
       // load, play, update...
   }

   const auto result = engine.run();
   audio.shutdown();
   return result.exitCode();
