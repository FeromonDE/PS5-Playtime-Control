# PS5 Playtime Control

Experimental notification-only playtime monitor for local PS5 profiles. Target: firmware 13.20, already running a compatible ELF loader. No PSN, patches, game termination, profile locking or system database writes. Not yet tested on a console.

## Configuration (initial version)
On PS5 create /data/ps5-playtime-control/limits.txt. Each line contains a local user ID in hexadecimal followed by seven daily limits in minutes (Monday through Sunday). Example (replace ID):

    12345678 60 60 60 60 60 120 120

Use -1 for unlimited and 0 to notify immediately. Unlisted profiles are unaffected. The file is reread on each sample; replace it atomically when editing. User IDs are printed on changes and can be found in /data/ps5-playtime-control/status.txt. Optional timezone.txt contains a POSIX TZ rule on one line, e.g. CET-1CEST,M3.5.0,M10.5.0/3 for Germany. Otherwise uses runtime local time.

## Behavior
Native toast at 15, 5, 1 minutes remaining and once at limit. If starting inside multiple thresholds, show only the most urgent. Counters and notification flags stored separately for each local user and calendar date. Checkpoint every 30 seconds and on transitions; abrupt shutdown may lose up to 30 seconds. Monotonic sampling rejects long gaps. No work is needed while console is off: on next run the current date selects its own counter. Midnight boundary has at most one sampling interval of undercount. No network listener or web UI in this prototype.

## Known limitations
The initial adapter uses foreground user and running big-app title ID (PPSA/CUSA). Running big-app status is not proof of visible gameplay, so the home screen with a game left running and local multiplayer/user switching can be misattributed. Validate this on firmware 13.20 before relying on the counter. The ELF requires a loader that can keep a normal background payload running and access the exported user/system services. If those services fail the monitor does not count. No kernel offsets, injections or privilege modifications.

## Build
Install [ps5-payload-dev/sdk](https://github.com/ps5-payload-dev/sdk), set PS5_PAYLOAD_SDK and run make. GitHub Actions build is manual. Copy the resulting ps5-playtime-control.elf to your normal payload location and configure startup in your existing manager after testing.

## Files
Only /data/ps5-playtime-control is written. State is saved using temporary file + fsync + rename. Delete an individual dated state file only if you intentionally want to reset that day's counter.

Sources for public homebrew APIs: ps5-payload-dev/sdk, ps5-payload-dev/elfldr, john-tornblom/ps5-payload-hbldr, Itemzflow.
