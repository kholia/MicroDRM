use std::{env, fs, path::PathBuf, process::Command};

fn setting(name: &str) -> PathBuf {
    println!("cargo:rerun-if-env-changed={name}");
    PathBuf::from(env::var_os(name).unwrap_or_else(|| panic!("missing {name}")))
}

fn main() {
    let output = PathBuf::from(env::var_os("OUT_DIR").unwrap());
    println!("cargo:rerun-if-changed=memory.x");
    println!("cargo:rerun-if-changed=../generate_tables.py");
    let generated = fs::File::create(output.join("mw_tables.rs")).unwrap();
    assert!(
        Command::new("python3")
            .arg("../generate_tables.py")
            .stdout(generated)
            .status()
            .unwrap()
            .success()
    );
    if env::var("CARGO_CFG_TARGET_ARCH").as_deref() != Ok("arm") {
        return;
    }
    fs::copy("memory.x", output.join("memory.x")).unwrap();
    println!("cargo:rustc-link-search={}", output.display());
    for (bin, stack, workspace) in [("receiver", 65536, 212992), ("psram-test", 16384, 0)] {
        println!("cargo:rustc-link-arg-bin={bin}=--wrap=memcpy");
        println!("cargo:rustc-link-arg-bin={bin}=--defsym=__core0_stack_size={stack}");
        println!("cargo:rustc-link-arg-bin={bin}=--defsym=__workspace_min={workspace}");
    }
    if !cfg!(feature = "audio") {
        return;
    }
    let fdk = setting("MW_FDK_SOURCE");
    let lib = setting("MW_FDK_BUILD");
    let linker = Command::new("arm-none-eabi-gcc")
        .args([
            "-mcpu=cortex-m33",
            "-mthumb",
            "-mfloat-abi=hard",
            "-mfpu=fpv5-sp-d16",
            "-print-file-name=libm.a",
        ])
        .output()
        .expect("locate ARM GNU libraries");
    assert!(linker.status.success(), "ARM GNU library lookup failed");
    let libm = PathBuf::from(String::from_utf8(linker.stdout).unwrap().trim());
    assert!(libm.is_file(), "ARM GNU libm is missing");
    println!(
        "cargo:rustc-link-search=native={}",
        libm.parent().unwrap().display()
    );
    println!("cargo:rustc-link-lib=static=m");
    println!("cargo:rustc-link-lib=static=c");
    println!("cargo:rerun-if-changed=src/fdk.c");
    println!(
        "cargo:rerun-if-changed={}",
        lib.join("libfdk-aac.a").display()
    );
    cc::Build::new()
        .file("src/fdk.c")
        .flag("-isystem")
        .flag(fdk.join("libAACdec/include").as_os_str())
        .flag("-isystem")
        .flag(fdk.join("libSYS/include").as_os_str())
        .compile("mw_fdk");
    println!("cargo:rustc-link-search=native={}", lib.display());
    println!("cargo:rustc-link-lib=static=fdk-aac");
    println!("cargo:rustc-link-lib=static=nosys");
    for symbol in ["malloc", "calloc", "free", "realloc"] {
        println!("cargo:rustc-link-arg-bin=receiver=--wrap={symbol}");
    }
    if cfg!(feature = "ffmpeg") {
        let source = setting("MW_FFMPEG_SOURCE");
        let build = setting("MW_FFMPEG_BUILD");
        println!("cargo:rerun-if-changed=../mw_xhe.c");
        cc::Build::new()
            .file("../mw_xhe.c")
            .include(&build)
            .include(&source)
            .include(source.join("compat/atomics"))
            .include(source.join("compat/atomics/dummy"))
            .flag("-fno-short-enums")
            .opt_level(3)
            .compile("mw_xhe");
        for library in ["avcodec", "avutil"] {
            let dir = build.join(format!("lib{library}"));
            println!(
                "cargo:rerun-if-changed={}",
                dir.join(format!("lib{library}-mw.a")).display()
            );
            println!("cargo:rustc-link-search=native={}", dir.display());
            println!("cargo:rustc-link-lib=static={library}-mw");
        }
        println!("cargo:rustc-link-arg-bin=receiver=--wrap=ff_ps_init_common");
    }
}
