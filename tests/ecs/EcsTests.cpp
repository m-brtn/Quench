#include "Test.h"

#include <quench/core/Log.h>
#include <quench/ecs/World.h>

#include <string>
#include <vector>

using namespace quench;

namespace {

struct Position {
    float x = 0.0F;
};
struct Velocity {
    float x = 0.0F;
};
struct Doomed {};

} // namespace

QUENCH_TEST(fixed_step_and_update_run_their_own_systems) {
    ecs::World world;
    int fixedRuns = 0;
    int updateRuns = 0;
    float fixedDt = 0.0F;
    float updateDt = 0.0F;
    world.flecs().system("Fixed").kind<ecs::FixedStep>().run([&](flecs::iter& it) {
        ++fixedRuns;
        fixedDt = it.delta_time();
    });
    world.flecs().system("Frame").run([&](flecs::iter& it) {
        ++updateRuns;
        updateDt = it.delta_time();
    });

    for (int i = 0; i < 3; ++i) world.fixedStep(1.0F / 120.0F);
    CHECK(fixedRuns == 3, "fixed system ran %d times", fixedRuns);
    CHECK(updateRuns == 0, "frame system ran %d times in fixed steps", updateRuns);
    CHECK(fixedDt > 0.0083F && fixedDt < 0.0084F, "fixed dt %f", double(fixedDt));

    for (int i = 0; i < 2; ++i) world.update(0.016F);
    CHECK(fixedRuns == 3, "fixed system ran %d times after updates", fixedRuns);
    CHECK(updateRuns == 2, "frame system ran %d times", updateRuns);
    CHECK(updateDt > 0.0159F && updateDt < 0.0161F, "frame dt %f", double(updateDt));

    const ecs::Stats stats = world.stats();
    CHECK(stats.fixedSteps == 3 && stats.updates == 2, "steps %llu updates %llu",
          static_cast<unsigned long long>(stats.fixedSteps), static_cast<unsigned long long>(stats.updates));
    CHECK(stats.fixedSystems == 1, "fixed systems %d", stats.fixedSystems);
    CHECK(stats.systems >= 2, "systems %d", stats.systems);
}

QUENCH_TEST(fixed_systems_run_in_the_order_they_were_made) {
    ecs::World world;
    std::string order;
    for (const char* name : {"a", "b", "c", "d"}) {
        world.flecs().system(name).kind<ecs::FixedStep>().run([&order, name](flecs::iter&) { order += name; });
    }
    world.fixedStep(0.01F);
    world.fixedStep(0.01F);
    CHECK(order == "abcdabcd", "order %s", order.c_str());
}

QUENCH_TEST(systems_move_and_delete_entities) {
    ecs::World world;
    flecs::world& ecs = world.flecs();
    ecs.component<Position>();
    ecs.component<Velocity>();
    ecs.component<Doomed>();
    ecs.system<Position, const Velocity>("Move").kind<ecs::FixedStep>().each(
        [](flecs::iter& it, size_t, Position& p, const Velocity& v) { p.x += v.x * it.delta_time(); });
    // Deleting inside a system is deferred to the end of the step.
    ecs.system<const Position>("Reap").kind<ecs::FixedStep>().each([](flecs::entity e, const Position& p) {
        if (p.x > 1.0F) e.add<Doomed>();
    });
    ecs.system("Bury").kind<ecs::FixedStep>().with<Doomed>().each([](flecs::entity e) { e.destruct(); });

    const int before = world.stats().entities;
    std::vector<flecs::entity> entities;
    for (int i = 0; i < 100; ++i) {
        entities.push_back(ecs.entity().set<Position>({0.0F}).set<Velocity>({i < 40 ? 4.0F : 1.0F}));
    }
    CHECK(world.stats().entities - before == 100, "made %d", world.stats().entities - before);

    // 0.5 s in steps of 0.1 s: the fast ones pass x = 1 after the third step, are marked in it and gone a step later.
    for (int i = 0; i < 5; ++i) world.fixedStep(0.1F);
    CHECK(world.stats().entities - before == 60, "left %d", world.stats().entities - before);
    CHECK(!entities[0].is_alive(), "a fast entity is still alive");
    REQUIRE(entities[99].is_alive(), "a slow entity is gone");
    const float x = entities[99].get<Position>().x;
    CHECK(x > 0.49F && x < 0.51F, "x %f", double(x));
}

// While systems run, the world is read-only and a system writes through its stage (docs/ecs.md, "Rules"): the stage
// queues what it is told and Flecs merges it into the world. A change made through the world itself in a system is a
// Flecs assertion in builds with assertions and a change under the running systems without them (the demo's ECS
// section made its entities that way until 2026-12-03). Both steps, with a helper as a game has them: it makes an
// entity in whatever it is given, a stage inside a system and the world outside.
QUENCH_TEST(a_system_makes_entities_through_its_stage) {
    const auto make = [](const flecs::world& into, float speed) {
        return into.entity().set<Position>({0.0F}).set<Velocity>({speed});
    };
    for (const bool fixed : {true, false}) {
        ecs::World world;
        flecs::world& ecs = world.flecs();
        ecs.component<Position>();
        ecs.component<Velocity>();
        const auto step = [&](float dt) { fixed ? world.fixedStep(dt) : world.update(dt); };
        const flecs::entity_t phase = fixed ? ecs.id<ecs::FixedStep>() : flecs::entity_t(flecs::OnUpdate);

        bool worldReadonly = false;
        bool stageReadonly = true;
        bool stageIsStage = false;
        int seenBySpawn = -1;
        // write(): what the system's commands add. The pipeline merges them before the next system that matches one
        // of these components, so Move sees an entity in the step it was made in.
        ecs.system("Spawn").kind(phase).write<Position>().write<Velocity>().run([&](flecs::iter& it) {
            worldReadonly = it.world().is_readonly();
            stageReadonly = it.stage().is_readonly();
            stageIsStage = it.stage().is_stage();
            for (int i = 0; i < 10; ++i) make(it.stage(), 2.0F);
            seenBySpawn = it.world().count<Position>();
        });
        int moved = 0;
        ecs.system<Position, const Velocity>("Move").kind(phase).each(
            [&](flecs::iter& it, size_t, Position& p, const Velocity& v) {
                p.x += v.x * it.delta_time();
                ++moved;
            });

        step(0.5F);
        CHECK(worldReadonly, "fixed %d: the world is writable in a system", int(fixed));
        CHECK(stageIsStage && !stageReadonly, "fixed %d: stage %d, read-only %d", int(fixed), int(stageIsStage),
              int(stageReadonly));
        CHECK(seenBySpawn == 0, "fixed %d: %d entities in the world before the merge", int(fixed), seenBySpawn);
        CHECK(moved == 10, "fixed %d: %d entities moved in the step they were made in", int(fixed), moved);
        CHECK(ecs.count<Position>() == 10, "fixed %d: %d entities", int(fixed), ecs.count<Position>());

        // Between the steps the world is written directly, and the entity is there at once.
        CHECK(!ecs.is_readonly(), "fixed %d: the world is read-only between the steps", int(fixed));
        const flecs::entity own = make(ecs, 4.0F);
        CHECK(ecs.count<Position>() == 11, "fixed %d: %d entities", int(fixed), ecs.count<Position>());
        moved = 0;
        step(0.5F);
        CHECK(seenBySpawn == 11, "fixed %d: %d entities at the second step", int(fixed), seenBySpawn);
        CHECK(moved == 21, "fixed %d: %d entities moved in the second step", int(fixed), moved);
        const float x = own.get<Position>().x;
        CHECK(x > 1.99F && x < 2.01F, "fixed %d: x %f", int(fixed), double(x));
    }
}

// Without write() nothing tells the pipeline what a system's commands add: they are merged at the end of the step.
// (One entity is there from the start: a system that matches nothing is not in the schedule, and the merge that gives
// it its first entity puts it there and runs it in that step.)
QUENCH_TEST(commands_nobody_announced_merge_at_the_end_of_the_step) {
    ecs::World world;
    flecs::world& ecs = world.flecs();
    ecs.component<Position>();
    ecs.entity().set<Position>({0.0F});
    ecs.system("Spawn").kind<ecs::FixedStep>().run([](flecs::iter& it) { it.stage().entity().set<Position>({0.0F}); });
    int seen = 0;
    ecs.system<const Position>("Count").kind<ecs::FixedStep>().each([&](const Position&) { ++seen; });

    world.fixedStep(0.1F);
    CHECK(seen == 1, "%d entities seen in the first step", seen);
    CHECK(ecs.count<Position>() == 2, "%d entities after the first step", ecs.count<Position>());
    seen = 0;
    world.fixedStep(0.1F);
    CHECK(seen == 2, "%d entities seen in the second step", seen);
    CHECK(ecs.count<Position>() == 3, "%d entities after the second step", ecs.count<Position>());
}

// An immediate system runs while the world is writable, for a system that has to see its own changes at once: what
// it does to the world (it.world()) is there in its next line. It still must not move the entities it iterates.
QUENCH_TEST(an_immediate_system_writes_to_the_world) {
    ecs::World world;
    flecs::world& ecs = world.flecs();
    ecs.component<Position>();
    bool worldReadonly = true;
    int seenBySpawn = -1;
    ecs.system("Spawn").kind<ecs::FixedStep>().immediate().run([&](flecs::iter& it) {
        worldReadonly = it.world().is_readonly();
        for (int i = 0; i < 5; ++i) it.world().entity().set<Position>({1.0F});
        seenBySpawn = it.world().count<Position>();
    });
    int seen = 0;
    ecs.system<const Position>("Count").kind<ecs::FixedStep>().each([&](const Position&) { ++seen; });

    world.fixedStep(0.1F);
    CHECK(!worldReadonly, "the world is read-only in an immediate system");
    CHECK(seenBySpawn == 5, "%d entities in the world inside the system", seenBySpawn);
    CHECK(seen == 5, "%d entities seen by the next system", seen);
}

QUENCH_TEST(flecs_has_no_threads_and_logs_to_the_engine) {
    ecs::World world;
    CHECK(!ecs_os_has_threading(), "Flecs could start threads");

    std::vector<std::string> messages;
    const int sink = log::addSink([&](log::Level level, std::string_view category, std::string_view message) {
        if (category == "ecs" && level == log::Level::Warning) messages.emplace_back(message);
    });
    log::setStderr(false);
    ecs_warn("a warning from Flecs %d", 7);
    log::setStderr(true);
    log::removeSink(sink);
    REQUIRE(messages.size() == 1, "%zu messages", messages.size());
    CHECK(messages[0].find("a warning from Flecs 7") != std::string::npos, "message %s", messages[0].c_str());
}

// Flecs's assertion on a world that a system changed directly names only its flag and a line of flecs.c; the engine's
// log says what to do next to it. (The text is logged here as Flecs logs it: the assertion itself ends the process.)
QUENCH_TEST(a_change_of_the_world_under_its_systems_is_explained) {
    ecs::World world;
    std::vector<std::string> errors;
    const int sink = log::addSink([&](log::Level level, std::string_view category, std::string_view message) {
        if (category == "ecs" && level == log::Level::Error) errors.emplace_back(message);
    });
    log::setStderr(false);
    ecs_fatal("assert(!(world->flags & EcsWorldReadonly)) (INTERNAL_ERROR)");
    ecs_err("another error %d", 3);
    log::setStderr(true);
    log::removeSink(sink);
    REQUIRE(errors.size() == 3, "%zu errors", errors.size());
    CHECK(errors[0].find("EcsWorldReadonly") != std::string::npos, "message %s", errors[0].c_str());
    CHECK(errors[1].find("it.stage()") != std::string::npos && errors[1].find("docs/ecs.md") != std::string::npos,
          "message %s", errors[1].c_str());
    CHECK(errors[2].find("another error 3") != std::string::npos, "message %s", errors[2].c_str());
}

QUENCH_TEST(two_worlds_are_independent) {
    ecs::World first;
    ecs::World second;
    first.flecs().component<Position>();
    second.flecs().component<Position>();
    for (int i = 0; i < 10; ++i) first.flecs().entity().set<Position>({1.0F});
    for (int i = 0; i < 3; ++i) second.flecs().entity().set<Position>({2.0F});
    CHECK(first.flecs().count<Position>() == 10, "first %d", first.flecs().count<Position>());
    CHECK(second.flecs().count<Position>() == 3, "second %d", second.flecs().count<Position>());
}
