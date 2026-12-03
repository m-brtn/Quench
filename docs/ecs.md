# ECS

`quench_ecs` is an entity component system for a game's own objects: enemies, projectiles, pickups, anything a game
has many of and wants to process by what it is made of. It is optional and headless. Nothing else in the engine uses
it, and engine APIs keep taking plain handles (a scene instance, a physics body, a crowd agent), which a game stores
in components. Asked by the user on 2026-11-14 for a game with many kinds of objects; built the same day. All
documentation: [index](README.md).

It is [Flecs](https://github.com/SanderMertens/flecs) 4.2.0, not a wrapper around it: a game uses Flecs's own C++
API for entities, components, queries, systems and observers (its manual:
<https://www.flecs.dev/flecs/md_docs_2Docs.html>). The engine adds the few things that make it fit:

| What | How |
|---|---|
| Systems that follow the game interface | `ecs::World::fixedStep(dt)` runs the systems of the fixed step, `ecs::World::update(dt)` every other system |
| The engine's log | Flecs's messages go to `quench::log`, category `ecs`; beside Flecs's assertion on a world that was changed while its systems run, a line says what to do (see "Rules") |
| No threads of its own | Flecs's thread functions are taken out; asking it for worker threads is an error it reports |
| Counters | `ecs::World::stats()`: entities, tables, systems, calls and wall time of the two steps |

## Use

Link `quench_ecs` and include `<quench/ecs/World.h>` (it includes `<flecs.h>`).

```cpp
struct Position { glm::vec3 value; };
struct Velocity { glm::vec3 value; };
struct Visual { quench::render::InstanceId instance; }; // an engine handle in a component

quench::ecs::World world;
flecs::world& ecs = world.flecs();

// A system of the fixed step: Game::fixedStep runs it.
ecs.system<Position, const Velocity>("Move").kind<quench::ecs::FixedStep>().each(
    [](flecs::iter& it, size_t, Position& p, const Velocity& v) { p.value += v.value * it.delta_time(); });

// A system of the frame: Game::update runs it, once per frame however many fixed steps ran.
ecs.system<const Position, const Visual>("Draw").each(
    [&scene](const Position& p, const Visual& v) { scene.setTransform(v.instance, placed(p.value)); });

// An observer gives the engine handle back when the entity ends.
ecs.observer<const Visual>().event(flecs::OnRemove).each(
    [&scene](const Visual& v) { scene.removeInstance(v.instance); });

// Outside the systems the world is written directly.
ecs.entity().set<Position>({{0, 1, 0}}).set<Velocity>({{1, 0, 0}}).set<Visual>({instance});

// Inside a system, through its stage (see "Rules"): it.stage() for new entities, the iterator's entities for
// those it visits. write() names what the commands add, so that Move sees a new entity in the same step.
ecs.system("Spawn").kind<quench::ecs::FixedStep>().write<Position>().write<Velocity>().run([](flecs::iter& it) {
    it.stage().entity().set<Position>({{0, 1, 0}}).set<Velocity>({{1, 0, 0}});
});

void Game::fixedStep(App&, double dt) { world.fixedStep(float(dt)); }
void Game::update(App&, double frameDt) { world.update(float(frameDt)); }
```

## The two steps

- **The fixed step.** A system made with `.kind<ecs::FixedStep>()` runs in `World::fixedStep(dt)`. Its systems run
  in the order they were made. Simulation belongs here: the app calls `Game::fixedStep` with the same `dt` every
  time, and exactly once per frame in scripted runs, so the result is the same in every run.
- **The frame.** Every other system runs in `World::update(dt)`, through Flecs's own phases (`flecs::OnUpdate` when
  a system names none, `flecs::OnStore` for what hands data to the renderer, and the others). Systems of one phase
  run in the order they were made.
- Both take a time above 0 (a `QUENCH_ASSERT`). Flecs reads 0 as "measure the time yourself", which a deterministic
  run must never get, so a value at or below 0 becomes one microsecond in builds without assertions.
- While the systems of a step run, the world is read-only. A system changes what entities are made of (making or
  deleting one, adding or removing a component) through its stage, which queues the change. Flecs merges the queue
  into the world at the end of the step, or earlier: before the next system that matches a component the writing
  system named with `.write<T>()`. A system that matches no entity yet is not in the schedule; the merge that gives
  it its first one puts it there, and it runs in that step.

## Rules

- **Inside a system, write through its stage, never through the world.** `World::flecs()` is the world itself, and
  so is `it.world()`. Flecs 4.2.0 does not queue what is done to the world while systems run (its `flecs.h`, "Begin
  readonly mode"; `docs/Systems.md`, "Staging"): making or changing an entity through it from inside a system,
  `world.flecs().entity().set<Position>(...)` in a system's function or in one it calls, is a Flecs assertion in
  Debug builds
  (`assert(!(world->flags & EcsWorldReadonly))`; the engine logs a line beside it that names this rule) and,
  without assertions, a change of the tables under the system that iterates them. Reading through the world
  (`count`, `get`, a query) is fine. What to use instead:
  - the entities the iterator hands out (`flecs::entity e` in `each`, `it.entity(row)`): they belong to the stage,
    so `e.set<T>()`, `e.add<T>()`, `e.remove<T>()` and `e.destruct()` are queued;
  - `it.stage()`, the stage as a `flecs::world`, to make entities: `it.stage().entity().set<T>(...)`. A function
    that makes entities for systems and for code outside them takes the `flecs::world` to write to, the stage or
    the world (the demo's `spawnOne`);
  - `entity.stage(it)` for a handle that was kept from outside;
  - `.write<T>()` on the system for every component its commands add, when a later system of the same step has to
    see them; without it they arrive at the end of the step;
  - `.immediate()` for a system that has to see its own changes at once: it runs while the world is writable and
    writes to `it.world()`, but must not move the entities it iterates into or out of their table.

  The demo's section made its entities through the world from its Spawn system until 2026-12-03: its Debug and
  sanitizer runs aborted at the first entity, its Release runs did not show it.

- **One thread uses a world.** Systems run on the thread that calls `fixedStep` and `update`, a game's main thread.
  Work for other threads goes to the engine's job system from inside a system (`app.jobs()`), as everywhere else.
  Flecs's own worker threads (`set_threads`, `multi_threaded()`) are not available: the engine has one thread pool.
- **Destroy the world before what its components point at.** An observer that gives a handle back runs when the
  world is destroyed too: declare the scene (or the physics world) before the `ecs::World`, or reset the world first
  in `shutdown`.
- **Queries and other Flecs objects go before the world.** A `flecs::query` kept as a member ends itself in its
  world when it is destroyed: after the world is gone, that is a crash at exit (found by the first game on the
  module, 2026-11-14). Reset such members (`m_query = {};`) before the `ecs::World` is destroyed, or declare them
  after it. Plain `flecs::entity` and `flecs::system` members are ids and may outlive the world unused.
- **A handle may be gone before the observer runs** when both are removed in one step: check with
  `Scene::contains()` before using it.
- **No reflection.** The Flecs build leaves out its reflection, JSON, script, REST and statistics addons
  (`cmake/Dependencies.cmake`), so there is no Flecs Explorer and no serialization of a world: a game saves what it
  needs itself.

## What is built

`include/quench/ecs/World.h`, `src/ecs/World.cpp`, Flecs from its two distribution files as `quench_flecs` with a
custom build: the C++ API, systems, pipelines, timers, modules, cached queries and prefabs.

The demo's section 16, `ecs` ([Engine demo](demo.md#sections)): a swarm of 600 entities (up to 4000) made of a
position, a velocity, a lifetime and a scene instance; six systems of the fixed step spawn, steer, move, charge,
discharge and age them, a system of the frame writes their transforms into the scene, and three observers give
instances back and change colours. Its panel switches systems off and on while they run.

## Verified

2026-11-14, on the Mac (M4 Pro), Release only:

- `quench_ecs_tests`, 5 cases, 5 passed: the two steps run their own systems with the time given; systems of the
  fixed step run in the order they were made; systems move, mark and delete entities and the counters follow; Flecs
  reports no threading and a Flecs warning arrives in the engine's log; two worlds are independent.
- The demo's `ecs` part in the three batches (SDL GPU's Metal driver, the native Metal backend, Vulkan through
  MoltenVK), 28 checks each: the swarm fills to its target; with a lifetime of half a second more than 2400 entities
  end and are replaced while the scene's instance count stays the same (none leaked); with a system switched off its
  part stops; a burst; a clear gives every instance back. Its capture is identical on the three backends.

2026-12-03, on the Mac (M4 Pro), after the section's Spawn system was moved onto its stage (until then the Debug and
sanitizer builds of the demo aborted in the section on Flecs's assertion, which a Release build compiles out):

- `quench_ecs_tests`, 9 cases, 9 passed in the Debug, ASan, TSan and Release builds: the five above; a system makes
  entities through its stage in both steps, the world read-only and unchanged inside it, and a later system of the
  same step meets them; commands nobody announced arrive at the end of the step; an immediate system writes to the
  world; Flecs's assertion on a world changed under its systems comes with the engine's explanation.
- The demo's smoke run, which fills the section's swarm, on SDL GPU's Metal driver and on the native Metal backend
  in the Debug, ASan and TSan builds: passed (it aborted there before). The section's own scenario in the Debug
  build on both: 27 checks, 0 failed.
- Release, `ctest -L "ecs|demo"`: the section's part and its capture pass unchanged on the three backends (Vulkan
  through MoltenVK).

Not run: the tests as WebAssembly under Node.js and in the iOS Simulator since the change, a phone, a browser. Not
measured: the cost of a step (the section shows it; no numbers were recorded). The user has not looked at the section
in motion.

## Open

- Worker threads for systems through the engine's job system (Flecs lets an OS layer supply its "tasks"; not tried).
- Reflection and saving a world, if a game needs them.
- The cost of large worlds on a phone.
