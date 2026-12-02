# Vendored AMD addrlib, unmodified. Flags match Mesa's meson.build for this directory:
# empty ADDR_FASTCALL (no regparm) and little-endian. DEBUG=0 keeps the assert path off.
set(BX_ADDRLIB "${CMAKE_CURRENT_SOURCE_DIR}/third_party/addrlib")
add_library(bx_addrlib STATIC
    "${BX_ADDRLIB}/src/addrinterface.cpp"
    "${BX_ADDRLIB}/src/core/addrelemlib.cpp"
    "${BX_ADDRLIB}/src/core/addrlib.cpp"
    "${BX_ADDRLIB}/src/core/addrlib1.cpp"
    "${BX_ADDRLIB}/src/core/addrlib2.cpp"
    "${BX_ADDRLIB}/src/core/addrlib3.cpp"
    "${BX_ADDRLIB}/src/core/addrobject.cpp"
    "${BX_ADDRLIB}/src/core/addrswizzler.cpp"
    "${BX_ADDRLIB}/src/core/coord.cpp"
    "${BX_ADDRLIB}/src/gfx9/gfx9addrlib.cpp"
    "${BX_ADDRLIB}/src/gfx10/gfx10addrlib.cpp"
    "${BX_ADDRLIB}/src/gfx11/gfx11addrlib.cpp"
    "${BX_ADDRLIB}/src/gfx12/gfx12addrlib.cpp"
    "${BX_ADDRLIB}/src/r800/ciaddrlib.cpp"
    "${BX_ADDRLIB}/src/r800/egbaddrlib.cpp"
    "${BX_ADDRLIB}/src/r800/siaddrlib.cpp"
)
target_include_directories(bx_addrlib PUBLIC
    "${BX_ADDRLIB}/inc"
    "${BX_ADDRLIB}/src"
    "${BX_ADDRLIB}/src/core"
    "${BX_ADDRLIB}/src/chip/gfx9"
    "${BX_ADDRLIB}/src/chip/gfx10"
    "${BX_ADDRLIB}/src/chip/gfx11"
    "${BX_ADDRLIB}/src/chip/gfx12"
    "${BX_ADDRLIB}/src/chip/r800"
)
target_compile_definitions(bx_addrlib PUBLIC ADDR_FASTCALL= LITTLEENDIAN_CPU DEBUG=0)
target_compile_options(bx_addrlib PRIVATE
    -mbmi
    -Wno-unused-variable
    -Wno-ignored-qualifiers
    -Wno-unused-local-typedefs
    -Wno-maybe-uninitialized
    -Wno-unused-but-set-variable
    -Wno-unused-function
    -Wno-sign-compare
    -Wno-type-limits
    -Wno-implicit-fallthrough
    -Wno-missing-field-initializers
    -Wno-cast-function-type
)

bx_add_shim_dll(xg_xs xg_xs xg_xs.def
    xg_xbox.cpp
    xg_addr.cpp
)
target_link_libraries(xg_xs PRIVATE bx_runtime_veh bx_addrlib kernel32)
target_compile_definitions(xg_xs PRIVATE ADDR_FASTCALL=)
