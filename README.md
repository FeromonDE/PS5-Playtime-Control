# PS5 Playtime Control

Experimental notification-only playtime monitor for local PS5 profiles. Target: firmware 13.20, already running a compatible ELF loader. No PSN, patches, game termination, profile locking or system database writes. Not yet tested on a console.

## Web interface (0.2.0)
Open http://PS5-IP:8788/ on a phone or PC on the same private IPv4 network. Read the generated 64-character access key from /data/ps5-playtime-control/web-token.txt using your existing trusted local file access, and enter it on the login screen. The key persists across restarts. The server rejects unauthenticated API requests and public IPv4 peers. HTTP is not encrypted: use only a trusted home LAN, do not forward the port, and do not expose it to the Internet. Delete the key file while the payload is stopped to generate a new one at startup.

The mobile-friendly Russian dashboard lists detected profiles (local user directories plus foreground user and configured IDs); names are resolved when user service permits, otherwise HEX IDs are shown. Manual ID entry is also available. Select a profile, set seven limits, copy Monday to other days if desired, save without restarting, and see today's elapsed and remaining time refreshed every three seconds. Unsaved edits are preserved during refresh. Status reflects the current experimental game detection, not a guarantee of foreground gameplay. If the web server fails to bind, playtime monitoring continues.

## Manual configuration (optional)
On PS5 create /data/ps5-playtime-control/limits.txt. Each line contains a local user ID in hexadecimal followed by seven daily limits in minutes (Monday through Sunday). Example (replace ID):

    12345678 60 60 60 60 60 120 120

Use -1 for unlimited and 0 to notify immediately. Unlisted profiles are unaffected. The file is reread on each sample; replace it atomically when editing. User IDs are printed on changes and can be found in /data/ps5-playtime-control/status.txt. Optional timezone.txt contains a POSIX TZ rule on one line, e.g. CET-1CEST,M3.5.0,M10.5.0/3 for Germany. Otherwise uses runtime local time.

## Behavior
Native toast at 15, 5, 1 minutes remaining and once at limit. If starting inside multiple thresholds, show only the most urgent. Counters and notification flags stored separately for each local user and calendar date. Checkpoint every 30 seconds and on transitions; abrupt shutdown may lose up to 30 seconds. Monotonic sampling rejects long gaps. No work is needed while console is off: on next run the current date selects its own counter. Midnight boundary has at most one sampling interval of undercount. The web interface is embedded in the ELF; no additional web files are needed. The listener uses TCP 8788.

## Known limitations
The initial adapter uses foreground user and running big-app title ID (PPSA/CUSA). Running big-app status is not proof of visible gameplay, so the home screen with a game left running and local multiplayer/user switching can be misattributed. Validate this on firmware 13.20 before relying on the counter. The ELF requires a loader that can keep a normal background payload running and access the exported user/system services. If those services fail the monitor does not count. No kernel offsets, injections or privilege modifications.

## Build
Install [ps5-payload-dev/sdk](https://github.com/ps5-payload-dev/sdk), set PS5_PAYLOAD_SDK and run make. GitHub Actions build is manual. Copy the resulting ps5-playtime-control.elf to your normal payload location and configure startup in your existing manager after testing.

## Files
Only /data/ps5-playtime-control is written. The web token and weekly limits are persisted there. State is saved using temporary file + fsync + rename. Delete an individual dated state file only if you intentionally want to reset that day's counter.

Sources for public homebrew APIs: ps5-payload-dev/sdk, ps5-payload-dev/elfldr, john-tornblom/ps5-payload-hbldr, Itemzflow.
