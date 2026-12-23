# app_metrics

## Live values
 app_capture publishes a snapshot to the single UI reader. Both builds use 60 half-second bins of six maxima in tenths of a percent, with independent latest readings. A slot tag makes gaps distinguishable from zero. The mic ring contains 80 RMS readings in tenths of dBFS. This view owns no sockets, credentials or file handles.

Each half-second slot also stores five 100 ms feed buckets and a presence mask. Set the current feed before calling wm_accumulate. A separate spectrum ring publishes 96-byte frequency columns, indexed by session and one-based frame number. Fetching a stale column must fail.


## WMJ1 history

Record size and original coordinates are unchanged. HEAD byte 80 bit 0
identifies writers that classify mechanical motion. FRAME byte 187 bit 3
selects MCS for a PLOT sample. WCS remains at byte 4, MCS at byte 132.
Normal NC feed and standalone MCS motion occupy separate spans and sections.
The live map uses wm_map_machine for mechanical motion and wm_map_add for
program points. Only the mechanical path accepts zero feed or tool number.

For older sectionless jobs with zero plot points the reader creates a
temporary seek index over the verified prefix. A positive-feed, zero-RPM,
line-zero T33 frame in status 1, or consecutive status-0 line-zero frames
with matching tool and changed XYZAC, can supply an MCS point. Never compare
across a missing response. No recovery rewrites the file or alters its
recorded footer counts. Original NC jobs with sections keep their own index.

The recording task in history.c owns the files and indexes. It mounts the shared NAND volume through the BSP and uses a private /nand/wm100 directory. Each job gets a new eight-digit ID. The recorder refuses to overwrite a file, format storage or prune jobs automatically. It reserves 4 MiB. On the host set WM_SIM_JOBS to an isolated directory to enable file-backed tests.

Only wm_record_begin arms recording. Idle, loss of the link and program end keep the writer open. A finish edge or changed program creates a new run on the next plottable sample. Repeated finish packets without another plot do not create empty runs. SECTION and INDEX records use formerly zeroed bytes at offsets 96 (uint32 run) and 100 (64-byte program). Old runs read as zero. wm_record_end gates producers before draining the tail, which requires no subsequent machine response. A batch with no accepted frames creates no file. Another explicit start is required after save, failure or restart.

During a batch, network observations enter a 1,024-slot PSRAM queue. Six recent spectra and a 350 ms delay let the worker associate the nearest audio center within 75 ms with an observation whose RTT is at most 150 ms. Unpaired measurements retain the missing-audio marker. A full queue counts dropped observations separately from missing network responses.

Every 192-byte little-endian record has a tag and CRC32. A header identifies the job. Section markers precede groups of plottable samples. FRAME also stores non-plotted machine states. The footer holds per-section seek entries followed by the job totals. The writer synchronizes every 128 frames and on close. If the footer is missing the reader reconstructs an index from the valid prefix without changing the file. An incomplete job is labeled. An index supports up to 8,192 sections subject to available RAM.

A single selected operation uses a page of up to 4,096 points. The overview retains the observed point with highest spindle load in each bucket and builds an offset table for the first 256 detail pages. Each detail page loads all of its plottable points in order. Both views retain the chosen point's original metrics and 96 bands. Run `sh tests/check-history.sh` at the project root. To include the recorded flip job, supply the directory containing the reference 00000001.wmj as its argument.

## Browser archive access

archive.h exposes a fixed-size catalog, one serial reader and explicit deletion of an exact numeric file revision. A filesystem mutex serializes these operations with the disk pump. The producer spinlock never protects a file or socket operation. A new recording cancels the reader before opening the writer. On removal all handles must be closed before reclaim. An in-memory high water mark avoids reusing a deleted ID within a boot. After restart the maximum surviving number is scanned again and old web sessions are invalid.

WMJ1 keeps its historical offsets. S is at byte 18. X, Y, Z and A are at 168, 170, 172 and 174. Byte pair 176–177 is reserved and zeroed for new frames. C remains at byte 178. Load values are signed little-endian int16 in tenths of a percent. Old files are read without rewriting.
