fn main() {
    let lib = pkg_config::probe_library("libopenjp2")
        .expect("libopenjp2 not found — install libopenjp2-7-dev");
    let mut build = cc::Build::new();
    build.file("src/openjp2_wrapper.c");
    for path in &lib.include_paths {
        build.include(path);
    }
    build.compile("openjp2_wrapper");
    for path in &lib.link_paths {
        println!("cargo:rustc-link-search=native={}", path.display());
    }
    for name in &lib.libs {
        println!("cargo:rustc-link-lib={name}");
    }
}
