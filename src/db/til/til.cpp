/**
 * @file til.cpp
 * @brief Locating, loading and importing the bundled type libraries.
 */
#include "til.hpp"
#include "core/log.hpp"
#include "db/til/pick.hpp"
#include "db/type_name.hpp"
#include "ui/widgets/progress.hpp"
#include <diskio.hpp>
#include <dirtree.hpp>
#include <filesystem>
#include <ida.hpp>
#include <kernwin.hpp>
#include <loader.hpp>
#include <registry.hpp>
#include <set>
#include <string>
#include <typeinf.hpp>
#include <vector>
#include "core/util.hpp"

namespace rv::til {

/** @brief The ABI the type libraries are built for, nullptr if there are none
 */
static const char* get_til_abi() {
	const bool is64 = inf_is_64bit();

	std::string procname = lower(inf_get_procname().c_str());

	// The tils live in the dir of their processor module (til/pc, til/arm)
	if (procname == "arm")
		return is64 && inf_get_filetype() == f_MACHO ? "applearm64" : nullptr;
	if (procname != "metapc") return nullptr;

	switch (inf_get_filetype()) {
	case f_PE:	  return is64 ? "msvc64" : "msvc32";
	case f_ELF:	  return is64 ? "itanium64" : "itanium32";
	case f_MACHO: return is64 ? "apple64" : "apple32";
	default:	  return nullptr;
	}
}

/** @brief Collects the til files matching a request while IDA walks a directory
 */
struct scanner_t : file_enumerator_t {
	std::string name;
	std::string abi;
	bool versioned = false;
	std::vector<TilEntry> found;

	int visit_file(const char* file) override {
		const char* base = qbasename(file);
		TilEntry e;
		const bool ok = versioned
							? parse_file_name(base, name, abi, &e)
							: parse_unversioned_file_name(base, name, abi, &e);
		if (ok) {
			e.file = file;
			found.push_back(e);
		}
		return 0;
	}
};

/**
 * @brief Looks for the tils where IDA itself looks for them
 * (`$IDAUSR/til/<proc>`, then `$IDADIR/til/<proc>`); the search is not
 * recursive
 */
static qstrvec_t til_dirs() {
	qstrvec_t dirs;

	// get_ida_subdirs(
	// 	&dirs, TIL_SUBDIR, IDA_SUBDIR_IDP | IDA_SUBDIR_ONLY_EXISTING);

	qstring user_dir = get_user_idadir();
	user_dir += "/til";
	dirs.add(user_dir);
	dirs.add(user_dir + "/pc");
	dirs.add(user_dir + "/arm");
	return dirs;
}

static std::vector<TilEntry> search_tils(
	const Request& req, const char* abi, qstring* searched) {
	const qstrvec_t dirs = til_dirs();

	scanner_t sc;
	sc.name = req.name;
	sc.abi = abi;
	sc.versioned = req.version != nullptr;

	qstring pattern;
	if (sc.versioned) pattern.sprnt("rv_%s_v*_%s.til", req.name, abi);
	else
		pattern.sprnt("rv_%s_%s.til", req.name, abi);

	char answer[QMAXPATH];
	for (const qstring& d : dirs) {
		if (!searched->empty()) *searched += '\n';
		*searched += d;
		enumerate_files(answer, sizeof(answer), d.c_str(), pattern.c_str(), sc);
	}

	return std::move(sc.found);
}

/**
 * @brief Whether the til at @p path is stored without IDA's zlib
 * (`TIL_ZIP`, a u32 after the 4-byte format of the 6-byte `IDATIL` signature)
 *
 * The libraries ship uncompressed so that their archive compresses across
 * versions; on disk that is several times larger than IDA's own form.
 */
static bool is_raw_til(const char* path) {
	FILE* f = qfopen(path, "rb");
	if (f == nullptr) return false;

	uchar h[14];
	const bool ok = qfread(f, h, sizeof h) == sizeof h;
	qfclose(f);

	if (!ok || memcmp(h, "IDATIL", 6) != 0) return false;

	const uint32 flags =
		h[10] | (h[11] << 8) | (h[12] << 16) | (uint32(h[13]) << 24);
	return (flags & TIL_ZIP) == 0;
}

/**
 * @brief Rewrites the til at @p path with IDA's zlib in place
 *
 * Stored beside it under a temporary name first and moved over the original
 * only when it is smaller and marked compressed, so a failure leaves the
 * original alone.
 *
 * @param before_out, after_out the sizes in bytes, on success
 */
static bool compress_til(
	const char* path, uint64* before_out, uint64* after_out) {
	namespace fs = std::filesystem;
	const fs::path file = fs::u8path(path);
	const std::string dir = file.parent_path().u8string();
	const std::string base = file.filename().u8string();
	const std::string tmp_name =
		"~rvz" + std::to_string(get_nsec_stamp() & 0xFFFFFF) + "_" + base;

	const fs::path tmp = file.parent_path() / tmp_name;

	qstring err;
	til_t* t = load_til(base.c_str(), &err, dir.c_str());
	if (t == nullptr) {
		rv_log("compress %s: cannot load: %s", path, err.c_str());
		return false;
	}

	t->flags |= TIL_ZIP;
	compact_til(t);
	// The full path as the name: with a `tildir` store_til may write to the
	// current directory instead, and an absolute name overrides it
	const bool stored = store_til(t, nullptr, tmp.u8string().c_str());
	free_til(t);

	std::error_code ec;
	const auto before = fs::file_size(file, ec);
	const auto after = stored ? fs::file_size(tmp, ec) : 0;

	if (!stored || ec || after == 0 || after >= before ||
		is_raw_til(tmp.u8string().c_str())) {
		rv_log("compress %s: failed, left as is", path);
		fs::remove(tmp, ec);
		return false;
	}

	fs::rename(tmp, file, ec); // replaces the original
	if (ec) {
		rv_log(
			"compress %s: cannot replace it: %s", path, ec.message().c_str());
		fs::remove(tmp, ec);
		return false;
	}

	*before_out = before;
	*after_out = after;
	return true;
}

/** @brief The installed REverb tils still stored raw */
static std::vector<std::string> raw_tils() {
	struct collector_t : file_enumerator_t {
		std::vector<std::string> found;
		int visit_file(const char* file) override {
			if (is_raw_til(file)) found.push_back(file);
			return 0;
		}
	} c;

	char answer[QMAXPATH];
	for (const qstring& d : til_dirs())
		enumerate_files(answer, sizeof(answer), d.c_str(), "rv_*.til", c);
	return std::move(c.found);
}

/**
 * @brief Compresses every raw REverb til, in a wait box with a cancel button
 */
static void compress_all() {
	const std::vector<std::string> files = raw_tils();
	ui::progress_t p(
		"Compressing the type libraries", files.size(), ui::progress_t::OWN);

	uint64 before = 0, after = 0;
	unsigned done = 0, failed = 0;
	for (const std::string& f : files) {
		// The count is shown when the box is refreshed, before this one
		if (!p.step(0)) break;

		uint64 b = 0, a = 0;
		if (compress_til(f.c_str(), &b, &a)) {
			before += b;
			after += a;
			done++;
		} else {
			failed++;
		}
		if (!p.step()) break;
	}

	rv_log("Compressed %u of %u type libraries: %u MB -> %u MB%s", done,
		unsigned(files.size()), unsigned(before >> 20), unsigned(after >> 20),
		failed != 0 ? " (see above for the ones that failed)" : "");
}

/** @brief The compression choice, kept in the IDA registry */
enum compression_t : int {
	ASK = -1,  ///< Not answered, or "only this one" last time
	NEVER = 0, ///< "Don't compress"
	ALL = 2,   ///< "Compress all": again for tils installed later
};

constexpr char COMPRESSION_KEY[] = "til_compression";

/**
 * @brief Compresses @p file, which is about to be added, when it is stored raw
 * and the user agrees
 *
 * The choices:
 * - all of them: now, and those installed later when one of them is used.
 *   Remembered
 * - only @p file: asked again for the next raw til
 * - none: remembered
 *
 * Cancel answers nothing, and asks again next time. The key is new
 * (`til_compression`): the older question (`compress_tils`) had no "all".
 */
static void maybe_compress(const char* file) {
	if (!is_raw_til(file)) return;

	const int saved = reg_read_int(COMPRESSION_KEY, ASK, "REverb");
	if (saved == NEVER) return;
	if (saved == ALL) {
		compress_all(); // a newer archive was extracted
		return;
	}
	if (batch) return; // unattended: nobody to ask

	// Works if til names have nothing a form would parse (no ~ < > :).
	qstring form;
	// IDA does not wrap form text, so keep lines short; hints must not
	// contain ':' (it ends the field).
	form.sprnt("STARTITEM 0\n"
			   "BUTTON YES* OK\n"
			   "BUTTON CANCEL Cancel\n"
			   "REverb: compress the type libraries\n\n"
			   "The type libraries are stored uncompressed\n"
			   "(about 2 GB if you extracted all of them).\n"
			   "Compressing them in place does not change their\n"
			   "contents, they only get about 8 times smaller.\n\n"
			   "<#Takes a few minutes. Libraries installed later "
			   "are compressed too#Compress ~a~ll of them now:R>\n"
			   "<#Takes a second or two. Asked again for the next "
			   "one#Compress only ~t~his one (%s):R>\n"
			   "<#Remembered#~D~on't compress:R>>\n\n",
		qbasename(file));

	ushort sel = 0;
	if (ask_form(form.c_str(), &sel) != ASKBTN_YES) return;

	switch (sel) {
	case 0:
		reg_write_int(COMPRESSION_KEY, ALL, "REverb");
		compress_all();
		return;
	case 2:	 reg_write_int(COMPRESSION_KEY, NEVER, "REverb"); return;
	default: break;
	}

	uint64 before = 0, after = 0;
	if (compress_til(file, &before, &after))
		rv_log("compressed %s: %u KB -> %u KB", qbasename(file),
			unsigned(before >> 10), unsigned(after >> 10));
}

size_t group_local_types(uint32 first, uint32 last, const char* folder) {

	dirtree_t* tree = get_std_dirtree(DIRTREE_LOCAL_TYPES);
	if (tree == nullptr || first >= last) return 0;

	qstring path;
	path.sprnt("/%s", folder);
	tree->mkdir(path.c_str()); // may exist from an earlier import

	tree->chdir("/");
	for (uint32 o = first; o < last; o++)
		tree->unlink(inode_t(o));

	size_t moved = 0;
	if (tree->chdir(path.c_str()) != DTE_OK) return 0;
	for (uint32 o = first; o < last; o++)
		if (tree->link(inode_t(o)) == DTE_OK) moved++;

	tree->chdir("/");
	return moved;
}

/**
 * @brief Copies every named type of @p src into the local types and groups them
 * in @p folder
 */
static void import_types(til_t* src, const char* label, const char* folder) {
	til_t* local = get_idati();

	qstrvec_t names;
	for (const char* n = first_named_type(src, NTF_TYPE); n != nullptr;
		n = next_named_type(src, n, NTF_TYPE))
		names.push_back(n);

	const uint64 t0 = get_nsec_stamp();
	const uint32 before = get_ordinal_count(local);
	const uint32 first = get_ordinal_limit(local);
	size_t failed = 0;

	// A name that is local when its turn comes was either there before or
	// came in as the dependency of an earlier type: left alone either way
	for (const qstring& n : names) {
		if (get_named_type(local, n.c_str(), NTF_TYPE | NTF_NOBASE) != 0)
			continue;
		if (copy_named_type(local, src, n.c_str()) == 0) failed++;
	}

	// copy_named_type gives its types consecutive new ordinals
	const size_t grouped =
		group_local_types(first, get_ordinal_limit(local), folder);

	rv_log("%s types: %u imported into local types (%s) in %u ms, %u failed",
		label, unsigned(get_ordinal_count(local) - before), folder,
		unsigned((get_nsec_stamp() - t0) / 1000000), unsigned(failed));
}

bool load(const Request& req) {
	const char* abi = get_til_abi();
	if (abi == nullptr) {
		rv_log(
			"%s types: no type libraries for this kind of binary", req.label);
		return false;
	}

	Version v;
	if (req.version != nullptr &&
		(*req.version == '\0' || !parse_version(req.version, &v))) {
		rv_log(
			"%s types: no version detected, no type library loaded", req.label);
		return false;
	}

	qstring searched;
	std::vector<TilEntry> tils = search_tils(req, abi, &searched);

	if (tils.empty()) {
		static std::set<std::string> reported;

		if (reported.insert(req.name).second) {

			warning("%s type libraries (rv_%s%s_%s.til) are not installed.\n\n"
					"Download the type library archive from the releases page "
					"and extract it to one of the following locations:\n%s\n\n"
					"No restart is needed",
				req.label, req.name, req.version != nullptr ? "_v*" : "", abi,
				searched.c_str());
		}

		return false;
	}

	const TilEntry* chosen = &tils[0];

	if (req.version != nullptr) {

		const Pick p = pick(tils, v);

		if (p.entry == nullptr) {
			rv_log("%s types: %s is older than the oldest type library, none "
				   "loaded",
				req.label, req.version);
			return false;
		}

		if (p.too_new)
			rv_log("%s types: warning: %s is newer than every type library; "
				   "using the newest (%s)",
				req.label, req.version, p.entry->name.c_str());

		chosen = p.entry;
	}

	til_t* local = get_idati();
	til_t* t = local->find_base(chosen->name.c_str());

	if (t == nullptr) {

		maybe_compress(chosen->file.c_str());

		const int r =
			add_til(chosen->file.c_str(), ADDTIL_INCOMP | ADDTIL_SILENT);

		if (r == ADDTIL_FAILED || r == ADDTIL_ABORTED) {
			rv_log(
				"%s types: could not add %s", req.label, chosen->file.c_str());
			return false;
		}

		if (r == ADDTIL_COMP) {
			rv_log(
				"%s types: %s is not for the compiler used in this IDB; using "
				"it anyway",
				req.label, chosen->name.c_str());
		}

		t = local->find_base(chosen->name.c_str());
	}

	if (t == nullptr) {
		rv_log("%s types: %s was added but is not among the type libraries",
			req.label, chosen->name.c_str());
		return false;
	}

	rv_log("%s types: using %s", req.label, chosen->file.c_str());
	if (req.import_types) {
		// "JUCE 6.1.2", "JUCE 7.0.13-security"
		qstring folder = req.label;
		if (req.version != nullptr)
			folder.cat_sprnt(" %d.%d.%d%s%s", chosen->v.major, chosen->v.minor,
				chosen->v.patch, chosen->suffix.empty() ? "" : "-",
				chosen->suffix.c_str());
		import_types(t, req.label, folder.c_str());
	}

	reset_type_cache();

	return true;
}

} // namespace rv::til
