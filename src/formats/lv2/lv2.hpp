#pragma once

namespace rv::taint {
struct extra_seeds_t;
}

namespace rv::lv2 {

// Finds the bundle's manifest.ttl (before the waitbox), asking for it if needed
void prepare();

// Finds the entry point descriptors and what their instantiate and
// extension_data check for
void scan();

// Types, names and comments what scan found, and adds the report sections
void label();

// The taint seeds label() found: run, through the audio port members
const taint::extra_seeds_t* extra_seeds();

} // namespace rv::lv2
