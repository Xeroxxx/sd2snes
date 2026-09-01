/* sd2snes - SD card based universal cartridge for the SNES
   patch.h: ROM patch support (IPS and BPS)
*/

#ifndef IPS_H
#define IPS_H

#include <stdint.h>

/* Maximum number of IPS patches shown in the selection menu */
#define IPS_MAX_PATCHES  8
/* Bytes reserved per display-name slot in the IPS SRAM list */
#define IPS_NAME_LEN     64
/* Bytes reserved per full-path slot in the IPS SRAM list */
#define IPS_PATH_LEN     256

/*
 * ips_pending_index: non-zero when a patch should be applied inside load_rom.
 * Set by the CMD_LOADROM handler in main.c before calling load_rom();
 * consumed (and cleared to 0) inside load_rom() after assert_reset/init.
 */
extern uint8_t ips_pending_index;

/*
 * ips_find_patches
 *   Scan the directory of rom_path for *.ips files whose name starts with
 *   the ROM stem (case-insensitive).  Up to IPS_MAX_PATCHES entries are
 *   sorted alphabetically and written to SRAM at sram_addr:
 *
 *     [sram_addr + 0]                          1 byte  num_patches (0..7)
 *     [sram_addr + 1 + N*IPS_NAME_LEN]        64 bytes display name (null-terminated)
 *     [sram_addr + 512 + N*IPS_PATH_LEN]     256 bytes full SD path  (null-terminated)
 *
 *   Returns num_patches.
 */
uint8_t ips_find_patches(const uint8_t *rom_path, uint32_t sram_addr);

/*
 * ips_apply
 *   Read the IPS full path for patch <index> (1-based) from SRAM at
 *   sram_addr + 512 + (index-1)*IPS_PATH_LEN, open it and apply the patch
 *   over the ROM already loaded in SRAM at rom_base_addr.
 *   Must be called while the SNES is held in hardware reset.
 *   original_rom_size is the byte length of the unpatched ROM image already
 *   in SRAM (romprops.romsize_bytes).  If the patch writes beyond this size
 *   the function zero-fills the gap first so that areas between IPS records
 *   contain 0x00 rather than leftover data from a previously loaded ROM.
 *
 *   rom_header_size is the number of bytes that were skipped at the start of
 *   the ROM file when loading into SRAM (i.e. the copier-header size, typically
 *   0 or 512).  If the IPS has records at offsets below 512 and rom_header_size
 *   is 0 the function auto-detects that the patch was authored for a headered
 *   ROM and applies a 512-byte offset correction automatically.
 *
 *   Returns the highest (offset + size) seen across all records — adjusted for
 *   the header offset — on success, or 0 on error.  If the returned value
 *   exceeds original_rom_size the caller must update the FPGA ROM mask.
 */
uint32_t ips_apply(uint32_t sram_addr, uint8_t index, uint32_t rom_base_addr,
                   uint32_t original_rom_size, uint32_t rom_header_size);

/*
 * bps_apply
 *   Apply a BPS patch at <index> (1-based) from the list stored at sram_addr.
 *   target_size is known from the BPS header so no two-pass scan is needed.
 *   Returns target_size on success, 0 on error.
 */
uint32_t bps_apply(uint32_t sram_addr, uint8_t index, uint32_t rom_base_addr,
                   uint32_t original_rom_size);

/* ------------------------------------------------------------------
 * Pre-patch header probe
 *
 * load_rom() must choose the FPGA core, the mapper and the ROM/RAM masks
 * from the cartridge header *before* the ROM is streamed into SDRAM, but a
 * patch is free to change that header: SA-1 / Super FX conversion hacks
 * swap the coprocessor, expansion hacks change the mapper, others change
 * the RAM size.  Deriving the real header only after patching costs a
 * second full stream-and-patch pass (~15 s for a 4 MB BPS target).
 *
 * patch_probe_header() instead reconstructs just the bytes smc_id() looks
 * at -- the six candidate header slots plus the reset-vector byte each of
 * them points at -- directly from the ROM file and the patch file, with no
 * SDRAM traffic at all.  smc_id() then identifies the patched cartridge up
 * front, the correct core is configured the first time, and the patch runs
 * exactly once.
 *
 * Offsets are in ROM-FILE space (they include the copier header when the
 * image has one), matching the addresses smc_headerscore() uses.
 *
 * The reconstruction is exact for IPS, and for BPS it is exact for
 * SourceRead, TargetRead and SourceCopy.  A BPS TargetCopy landing inside a
 * probed window would need target bytes the probe does not track; those
 * keep the original ROM's contents and *approx is set to 1.  load_rom()
 * re-checks the result against the patched image in SDRAM afterwards, so an
 * approximate probe can never boot the wrong configuration -- it only costs
 * the reload it was trying to avoid.
 * ------------------------------------------------------------------ */

/*
 * patch_probe_header
 *   patch_path      full SD path of the .ips/.bps file
 *   rom_path        full SD path of the ROM the patch applies to
 *   rom_header_size copier-header size of the ROM image (0 or 512)
 *   rom_file_size   size of the unpatched ROM file
 *   patched_size    out: size of the patched image in ROM-file terms
 *                        (i.e. including rom_header_size)
 *   approx          out: 1 if part of a probed window could not be
 *                        reconstructed exactly
 *
 *   Returns 1 when the patch file was opened and parsed and the probe
 *   buffer is populated, 0 when the patch is missing or malformed -- in
 *   which case load_rom() can abort while the menu is still alive.
 *
 *   On success the probed bytes are readable through patch_probe_read()
 *   until the next call to patch_probe_header().
 */
uint8_t patch_probe_header(const uint8_t *patch_path, const uint8_t *rom_path,
                           uint32_t rom_header_size, uint32_t rom_file_size,
                           uint32_t *patched_size, uint8_t *approx);

/*
 * patch_probe_read
 *   Serve size bytes of the probed (patched) image at ROM-file offset addr.
 *   Bytes outside every probed window are returned as 0 -- the probe covers
 *   exactly what smc_id() asks for, so that should not happen; it is
 *   reported on the console if it does.
 *   Returns the number of bytes written to buf (always size).
 */
uint16_t patch_probe_read(void *buf, uint32_t addr, uint16_t size);

/*
 * patch_apply
 *   Dispatcher: reads the stored SD path for <index>, detects the format
 *   from the file extension (.ips → ips_apply, .bps → bps_apply), and
 *   calls the appropriate apply function.
 *   rom_header_size is forwarded to ips_apply for copier-header correction
 *   (BPS encodes sizes explicitly so it is not needed there).
 *   Returns the required ROM size after patching (adj_max_end for IPS,
 *   target_size for BPS), or 0 on error.
 */
uint32_t patch_apply(uint32_t sram_addr, uint8_t index, uint32_t rom_base_addr,
                     uint32_t original_rom_size, uint32_t rom_header_size);

#endif /* IPS_H */
