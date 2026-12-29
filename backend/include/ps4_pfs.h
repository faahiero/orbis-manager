#ifndef ORBIS_PS4_PFS_H
#define ORBIS_PS4_PFS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PS4_PFS_MAX_SLOTS 64

/*
 * Returns 1 if native PFS save mounting (/dev/sbl_srv + libSceFsInternalForVsh.sprx,
 * or HOST_SIM mock when ORBIS_MOCK_PFS=1) is available in this process.
 */
int ps4_pfs_is_available(void);

/*
 * Lists save slots under /user/home/<user>/savedata/<title_id>/ that have both
 * a sealed key (<dir>.bin) and backing volume (sdimg_<dir> or <dir>).
 * Results are sorted lexicographically.
 */
int ps4_pfs_list_slots(const char *user_hex, const char *title_id,
                       char out_slots[][32], int max_slots, int *out_count);

/*
 * Returns 1 if the backing save slot (<dir>.bin + sdimg_<dir> or <dir>) exists.
 */
int ps4_pfs_slot_exists(const char *user_hex, const char *title_id, const char *dir_name);

/*
 * Mounts an encrypted PS4 save PFS image into a temporary directory using the
 * system's own /dev/sbl_srv + libSceFsInternalForVsh.sprx (same mechanism as
 * open-source Apollo Save Tool; no SceShellCore patching required).
 * Returns 0 on success and populates out_mount_path & out_handle.
 */
int ps4_pfs_mount(const char *user_hex, const char *title_id, const char *dir_name,
                  bool read_only, char *out_mount_path, size_t mount_cap,
                  int *out_handle);

/*
 * Unmounts a previously mounted save PFS image and removes its empty mount dir.
 * For HOST_SIM mocks with commit_changes=true, syncs edits back into the mock slot.
 */
int ps4_pfs_umount(const char *mount_path, int handle, bool commit_changes);

/*
 * Creates a brand-new encrypted save PFS image + sealed key (.bin) for
 * (user_hex, title_id, dir_name) sized to `blocks` (32 KiB per block).
 */
int ps4_pfs_create_save(const char *user_hex, const char *title_id,
                        const char *dir_name, uint64_t blocks);

/*
 * Returns the backing volume size in bytes for an existing save slot.
 * Returns 0 on success, -1 if slot is missing or invalid.
 */
int ps4_pfs_slot_size_bytes(const char *user_hex, const char *title_id,
                            const char *dir_name, uint64_t *out_bytes);

/*
 * Deletes a save slot's sealed key (<dir>.bin) and backing volume (sdimg_<dir>
 * or legacy <dir>). Returns 0 on success (including if already absent), -1 on error.
 */
int ps4_pfs_delete_slot(const char *user_hex, const char *title_id,
                        const char *dir_name);

/*
 * Atomically replaces dst_dir_name's sealed key and backing volume with those
 * from src_dir_name (used when an existing slot is too small for the new save).
 * Rolls back on failure and removes old backups on success.
 */
int ps4_pfs_replace_slot(const char *user_hex, const char *title_id,
                         const char *src_dir_name, const char *dst_dir_name);

/*
 * Inserts or updates the entry for (title_id, dir_name) in
 * /system_data/savedata/<user>/db/user/savedata.db.
 * If the database file does not exist yet (e.g. a brand-new local user),
 * creates the directory tree and initializes the exact PS4 savedata schema.
 */
int ps4_pfs_upsert_savedata_db(const char *user_hex, const char *title_id,
                               const char *dir_name, const char *main_title,
                               const char *sub_title, const char *detail,
                               uint64_t blocks, uint64_t free_blocks,
                               uint64_t account_id_u64, uint32_t user_param);

/*
 * Retrieves the console's 16-byte OpenPSID for PARAM.SFO PSID HMAC resigning.
 * Returns 0 on success, -1 if unavailable.
 */
int ps4_pfs_get_open_psid(uint8_t out_psid[16]);

#endif /* ORBIS_PS4_PFS_H */
