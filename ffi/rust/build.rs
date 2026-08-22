// execute : cargo run --release
fn main() {
    println!("cargo:rustc-link-search=native=.");
    println!("cargo:rustc-link-search=native=../../build_win/Debug");
    println!("cargo:rustc-link-search=native=../../build_win/Release");
    println!("cargo:rustc-link-search=native=../../build_win");
    println!("cargo:rustc-link-lib=ez_dbengine");
}