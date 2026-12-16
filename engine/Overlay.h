/**
 * @file Overlay.h
 * @brief Overlay A/B (SPEC §7.2): candidate libraries via LIBRARY_PATH, and the proof.
 *
 * Side B's children get LIBRARY_PATH=<overlay dir>:<the usual path>; side A's
 * children get the usual path. Before each block the engine runs rb_libprobe
 * with that block's environment and the names of the libraries in the overlay
 * directory. The block is valid only if, for every overlay library, a side-B
 * probe maps the file inside the overlay directory and a side-A probe maps one
 * outside it; otherwise the block is OVERLAY_NOT_APPLIED. Portable logic.
 */
#ifndef RENKUBENCH_OVERLAY_H
#define RENKUBENCH_OVERLAY_H

#include <map>
#include <string>
#include <vector>

namespace rb {

/** @brief The runtime loader's default LIBRARY_PATH on Haiku. */
const char* DefaultLibraryPath();

/** @brief LIBRARY_PATH for side B: @p overlayDir first, then @p current (or the default). */
std::string OverlayLibraryPath(const std::string& overlayDir, const char* current);

/** @brief Names of the libraries in @p dir (files named lib*.so*), sorted. */
std::vector<std::string> OverlayLibraryNames(const std::string& dir);

/** @brief rb_libprobe output -> mapped image paths keyed by file name (first match). */
std::map<std::string, std::string> ParseProbeOutput(const std::string& text);

/** @brief One overlay library as seen by a probe. */
struct OverlayLibrary {
	std::string name;
	std::string path;		///< mapped file, "" if not mapped
	std::string sha256;		///< of the mapped file, "" if unreadable
	bool fromOverlay = false;
};

/** @brief Verdict on one block's probe. */
struct OverlayCheck {
	bool applied = false;	///< B: all overlay libraries from the overlay; A: none from it
	std::string problem;	///< why not, "" if applied
	std::vector<OverlayLibrary> libraries;
};

/**
 * @brief Checks a probe of side @p side ("A" or "B").
 * @param overlayDir The overlay directory, already resolved with realpath().
 * @param resolve Resolves a mapped path to its real path (realpath), "" if impossible.
 */
OverlayCheck EvaluateProbe(const std::vector<std::string>& names,
	const std::map<std::string, std::string>& mapped, const std::string& overlayDir,
	const std::string& side, std::string (*resolve)(const std::string&));

}	// namespace rb

#endif	// RENKUBENCH_OVERLAY_H
