quench_weather_sounds(quench_squall_weather)
foreach(finish bark foliage limestone linen mulch pinna plaster wood)
    list(APPEND finish_colors materials/${finish}_color.jpg)
    list(APPEND finish_data materials/${finish}_mr.jpg materials/${finish}_normal.jpg)
endforeach()
quench_cook_assets(quench_squall_finishes SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}
    TEXTURES ${finish_colors} DATA_TEXTURES ${finish_data} FILES materials/CREDITS.md)
quench_add_game(quench_squall NAME "Serein Baths" OUTPUT_NAME quench-squall BUNDLE_ID org.quench.squall
    COOKED_ASSETS quench_squall_weather quench_squall_finishes
    SOURCES Squall.cpp Settings.cpp Architecture.cpp Furniture.cpp Vegetation.cpp LeafLitter.cpp Finish.cpp RainShelter.cpp Festoon.cpp Floats.cpp DonutPrint.cpp
            Court.cpp BarFit.cpp CourtProps.cpp TerraceSets.cpp)
quench_configure_target(quench_squall)
target_link_libraries(quench_squall PRIVATE quench_render quench_physics)
quench_add_shaders(quench_squall NAME squall_palms SOURCE shaders/palms.hlsl
    ENTRIES surface_vs:vertex surface_fs:fragment surface_basic_fs:fragment surface_shadow_vs:vertex
            surface_gbuffer_fs:fragment)
quench_add_shaders(quench_squall NAME squall_stone SOURCE shaders/stone.hlsl
    ENTRIES surface_vs:vertex surface_fs:fragment surface_basic_fs:fragment surface_gbuffer_fs:fragment)
quench_add_shaders(quench_squall NAME squall_vinyl SOURCE shaders/vinyl.hlsl
    ENTRIES surface_vs:vertex surface_fs:fragment surface_basic_fs:fragment surface_transmittance_fs:fragment
            surface_gbuffer_fs:fragment)
quench_add_shaders(quench_squall NAME squall_cloth SOURCE shaders/cloth.hlsl
    ENTRIES surface_vs:vertex surface_fs:fragment surface_basic_fs:fragment surface_shadow_vs:vertex
            surface_gbuffer_fs:fragment)
