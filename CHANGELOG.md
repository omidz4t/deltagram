# Changelog

<!-- release-commit: 20a0a46af19b744ca9f4bf3af58c26678456edeb -->

## 0.15.0 (2027-01-01)

### Features
- **android**: add the Deltagram port and signed ARM64 APK workflow ([57ca252](https://github.com/omidz4t/deltagram/commit/57ca252e4dd28860954f6ac2f519f2303a98900c))

## 0.14.11 (2027-01-01)

### Bug Fixes
- **landing**: reserve theme screenshot space during tab changes ([dfcf7a8](https://github.com/omidz4t/deltagram/commit/dfcf7a83d65b9693ff94d790512dfd4546da4dda))

## 0.14.10 (2026-12-26)

### Performance
- **updater**: move update downloads and SHA-256 verification off UI thread ([b10282d](https://github.com/omidz4t/deltagram/commit/b10282d4ea904b6f05bc81b8b85873d05f3eaea2))

## 0.14.9 (2026-12-26)

### Bug Fixes
- **webxdc**: eliminate Linux webview flicker and software WebGL crash ([e5c6de7](https://github.com/omidz4t/deltagram/commit/e5c6de7f51b48b24a8beb7a782b7343f74c32b1f))

## 0.14.8 (2026-12-21)

### Bug Fixes
- **macos**: ask for camera access before scanning a qr code ([cc7e41e](https://github.com/omidz4t/deltagram/commit/cc7e41edf43a9e13eab09f4febfb4544a3c19596))
- **qr**: pick the camera after access is given and keep typed invites ([a859feb](https://github.com/omidz4t/deltagram/commit/a859feb30876b66f9f8cfc917fb7af07ffc592ce))
- **qr**: attach the camera only after access is given ([c888da5](https://github.com/omidz4t/deltagram/commit/c888da5dfe82b9cb3656cde8f726b5a6a0d3ea68))

## 0.14.7 (2026-12-21)

### Bug Fixes
- **media**: keep the photo or file when its caption is edited ([e7abf4f](https://github.com/omidz4t/deltagram/commit/e7abf4f4f87da49bdcb6ccf779ba2a6e4e459c48))
- **media**: after review, add a link from an edit to the shared links ([d0616bd](https://github.com/omidz4t/deltagram/commit/d0616bdbb8214d9505f2c06c463cab728a210fe9))
- **media**: don't offer to replace media while editing in core profiles ([fea391b](https://github.com/omidz4t/deltagram/commit/fea391b90c8576a7aef9a73b401b45e098c5ad37))
- **media**: after review, close the attach menu and rich paste during core edits ([56fc02e](https://github.com/omidz4t/deltagram/commit/56fc02e7f0db2358d359ca2415b1a2aea4117fb6))
- **media**: keep captions that end in brackets ([122cc8d](https://github.com/omidz4t/deltagram/commit/122cc8d0b1855eeb15d9d16e24995a40395fc37d))
- **edit**: don't show text from before an edit in core profiles ([968d40e](https://github.com/omidz4t/deltagram/commit/968d40ee1b4f92946e7b3e7073d82e5f279f456a))
- **edit**: give core edits a request id ([0d791ee](https://github.com/omidz4t/deltagram/commit/0d791ee9495fe0368ff293546abadc1175241707))
- **edit**: after review, skip outdated answers and keep unsent edits ([59ccef4](https://github.com/omidz4t/deltagram/commit/59ccef4727219af704fe4a52ee4e38bdea543b34))

## 0.14.6 (2026-12-20)

### Bug Fixes
- **webxdc**: show and check exactly where a mini-app message goes ([aa9c128](https://github.com/omidz4t/deltagram/commit/aa9c128967a69d5ba03107893cd240f171d50d40))
- **webxdc**: name the members, refuse blocked contacts and test the decision ([e6a5592](https://github.com/omidz4t/deltagram/commit/e6a55921c02ff3e53da854f295f3a765493cbf44))

## 0.14.5 (2026-12-20)

### Bug Fixes
- **media**: label only jpeg photos as jpeg when copying or dragging ([5d5acac](https://github.com/omidz4t/deltagram/commit/5d5acacf169484fac4488aebf1b20f1fca97b9ce))
- **media**: after review, read broken, missing and svg photos safely ([7b1fd40](https://github.com/omidz4t/deltagram/commit/7b1fd40d5d2429d42ccd4eb2adf218f7b43953c9))
- **webxdc**: keep hidden mini-apps hidden and shared data in place ([2e1cd54](https://github.com/omidz4t/deltagram/commit/2e1cd54acbe509d2cd217f214a3b33a004a75b26))
- **webxdc**: check stored data again before every removal ([d5008ae](https://github.com/omidz4t/deltagram/commit/d5008ae8c79af30d986b3102543c3cb4dd2bce82))

### Performance
- **media**: decode a core photo once, when it is first shown ([9ef313b](https://github.com/omidz4t/deltagram/commit/9ef313bf8eb7db32ce18000455c557aa826faca8))

## 0.14.4 (2026-12-20)

### Performance
- **core**: skip re-encoding avatars that did not change ([a8328ed](https://github.com/omidz4t/deltagram/commit/a8328ed4b1e8ecc43f42e50417a82dc258f83206))
- **core**: release the avatar file before scaling it ([947a0c4](https://github.com/omidz4t/deltagram/commit/947a0c434d4b6a8be12ee8e2a204ccc6f6472d44))

## 0.14.3 (2026-12-20)

### Bug Fixes
- **windows**: build the libraries the 7.5.2 cmake files expect ([2816e0d](https://github.com/omidz4t/deltagram/commit/2816e0db70ebb84b6922215922737f9262bc1cf2))
- **windows**: complete the windows library set ([a6fe0b8](https://github.com/omidz4t/deltagram/commit/a6fe0b8195fea5c567cdcfeec01649c18237e365))
- **windows**: keep webrtc at the version tgcalls is written for ([edc042a](https://github.com/omidz4t/deltagram/commit/edc042ab04b9886a8fa7203e9d69d738df930b6c))
- **windows**: rebuild qt and the rust libraries when their inputs change ([17ddc41](https://github.com/omidz4t/deltagram/commit/17ddc41f2967b114680db5067177ce2a70770931))

## 0.14.2 (2026-12-19)

### Bug Fixes
- **calls**: open the camera only while video is on ([67c3390](https://github.com/omidz4t/deltagram/commit/67c33905dc7da8133a6f5e2240ed1d81c199bf20))
- **calls**: stop the camera in one step and invite with the current choice ([b8801ee](https://github.com/omidz4t/deltagram/commit/b8801ee8b3f2882cb27095468480b6e653bceb66))

## 0.14.1 (2026-12-19)

### Bug Fixes
- **webxdc**: keep data when its folder or core's answer is unclear ([9ecc7b5](https://github.com/omidz4t/deltagram/commit/9ecc7b530612c29a6424f397bf14a45cdac10ad9))
- **webxdc**: look up the sender with keys that core knows ([87398c7](https://github.com/omidz4t/deltagram/commit/87398c721577bbcd8785bb7655d51eae4594a5c2))

## 0.14.0 (2026-12-19)

### Features
- **webxdc**: ask before a mini-app sends a message ([a960c8e](https://github.com/omidz4t/deltagram/commit/a960c8eb8af847030e9bf8992abc6a6f2a643e24))

### Bug Fixes
- **windows**: check out the rust patches with lf endings ([eb781ef](https://github.com/omidz4t/deltagram/commit/eb781ef00dff7ce10d10d195db4caec477a44850))
- **windows**: build tdesktop_rust against the static c runtime ([841e579](https://github.com/omidz4t/deltagram/commit/841e579a4c09941aa49f70f47579756186321b40))
- **windows**: link tdesktop_rust with the msvc linker ([06d6e7a](https://github.com/omidz4t/deltagram/commit/06d6e7a83da9c63204f3a22933759bdac14c89da))
- **webxdc**: stop the crash when opening a mini-app on macos ([ca5409c](https://github.com/omidz4t/deltagram/commit/ca5409cf869bec8894ef6cc97c8b525553675fd6))
- **webview**: keep malformed storage tokens away from webkit on macos ([f5e4ee9](https://github.com/omidz4t/deltagram/commit/f5e4ee99cf6c534f9a6d93467a7fecd533bdb7b1))
- **webview**: open mini-apps in a real, offline window on macos ([f386d35](https://github.com/omidz4t/deltagram/commit/f386d3506f5ef02740c976acdc50f5c6771e76c9))
- **webxdc**: close mini-apps safely and remove their data on macos ([0da6182](https://github.com/omidz4t/deltagram/commit/0da618261405129b5e9110b477342d0b98353846))
- **macos**: give deltagram its own bundle identifier ([0da6dc4](https://github.com/omidz4t/deltagram/commit/0da6dc4c74436bf51491d8418eb411eece328b45))
- **webview**: cut mini-apps off the network below webkit's rules ([61dd023](https://github.com/omidz4t/deltagram/commit/61dd0236527fb5e596963487aa24f1ac20410519))
- **webxdc**: keep mini-app data apart and delete only what is certain ([a327fe7](https://github.com/omidz4t/deltagram/commit/a327fe73c080f9eea03c5261dfb6095be4b58b41))
- **macos**: refuse to package the app under another identifier ([b2216be](https://github.com/omidz4t/deltagram/commit/b2216be339b94395eb06e66e8c9c4d64d50dc819))
- **webxdc**: send only what the user was shown ([db0b68b](https://github.com/omidz4t/deltagram/commit/db0b68b2cd84e6117ae9dc3eac0609e3e02d5550))

## 0.13.2 (2026-12-19)

### Performance
- **macos**: strip local symbols from the packaged app ([5f361aa](https://github.com/omidz4t/deltagram/commit/5f361aa5d413b6ddd27182e730cf9694978afeea))

## 0.13.1 (2026-12-19)

### Bug Fixes
- **macos**: link every bundled library from inside the app ([caa743a](https://github.com/omidz4t/deltagram/commit/caa743a93a53e353791b2534273a4a9102ffcfd0))
- **macos**: close gaps in the bundle link check ([ef5a0da](https://github.com/omidz4t/deltagram/commit/ef5a0da50db09a9c38149e264eaefe21dd5a3eca))

## 0.13.0 (2026-12-19)

### Features
- **core**: add custom Core binary picker and fix macOS/Windows CI builds ([aae1602](https://github.com/omidz4t/deltagram/commit/aae160222a6a0c5ce1ccfad3f1d9309b67fa5d46))

## 0.12.1 (2026-12-19)

### Bug Fixes
- **landing**: ensure src/lib/assets exists before writing GitHub snapshots ([d1aed13](https://github.com/omidz4t/deltagram/commit/d1aed13c2beb8523db79b11ba194692b9022646c))

## 0.12.0 (2026-12-15)

### Features
- **chat**: improve Webxdc info messages, chat list summaries, and reaction updates ([9a37a0d](https://github.com/omidz4t/deltagram/commit/9a37a0dffcb37352f571d7a335f37226678416ec))

### Bug Fixes
- **linux**: bundle and enable xdgdesktopportal platform theme ([5db0183](https://github.com/omidz4t/deltagram/commit/5db01839da2a165fd7aac725ad82321187afa9f8))
- **voice**: fix short waveforms, preview painting, and ripple safety ([9600691](https://github.com/omidz4t/deltagram/commit/96006919c0199a0f73802a17c4311c12754250c8))

## 0.11.0 (2026-12-15)

### Features
- **profiles**: add Madmail and proxy setup to onboarding ([b88a433](https://github.com/omidz4t/deltagram/commit/b88a433298e50bd6882b8483c4d1bdd398e77feb))

## 0.10.0 (2026-12-14)

### Features
- **profiles**: pause sync for individual Chatmail profiles ([23cd846](https://github.com/omidz4t/deltagram/commit/23cd84620ef09d6696cc29cd1180ff0a486d65b3))

## 0.9.1 (2026-12-13)

### Bug Fixes
- **chat**: open reactions with the message context menu ([50fda73](https://github.com/omidz4t/deltagram/commit/50fda730e03328f37bf323bd1748e6dd11082705))

## 0.9.0 (2026-12-11)

### Features
- sync upstream tdesktop v7.5.2, profiles sidebar, and UI/perf fixes ([7b5c301](https://github.com/omidz4t/deltagram/commit/7b5c30190df0595c73275a1f528b5edcdb1928b0))

### Bug Fixes
- **webview**: restore DELTA_TEL_WRAPPER and preload libwebkitfix for Webxdc ([caf4148](https://github.com/omidz4t/deltagram/commit/caf414842e9bc716c5cab74bee83819558c30a60))
- show message reaction list in context menu and fix single-emoji draft alignment ([1aab1dd](https://github.com/omidz4t/deltagram/commit/1aab1dd3db311d512d18d8c04a22ec8012fb48f9))
- **ci**: ignore benign third-party example home paths in source audit ([9c574eb](https://github.com/omidz4t/deltagram/commit/9c574ebaff21a3e90f38417033100f9d9f02e29b))

## 0.8.0 (2026-12-10)

### Features
- native Core voice/video calls, call privacy, Core engine switcher, and updater fixes ([ef0eed0](https://github.com/omidz4t/deltagram/commit/ef0eed0fd12dbf9b0d734b188c5df604c8859937))

## 0.7.0 (2026-12-09)

### Features
- **ui**: add per-profile themes, fix GIF search visibility, polish QR/search UI, and upgrade chatlist preview stubs ([44e05cc](https://github.com/omidz4t/deltagram/commit/44e05cc41e2e3bf815b54689d7655938f554335d))

### Performance
- **ci**: speed up macOS builds with ObjC++ ccache, deploy cache, and lean Homebrew ([ca52467](https://github.com/omidz4t/deltagram/commit/ca524672b9f440de4491621228cbf7ec57092e96))

## 0.6.0 (2026-12-09)

### Features
- **ui**: add chat loading skeleton, transparent tray icon, and macOS PCH cache fix [skip ci] ([e842bb9](https://github.com/omidz4t/deltagram/commit/e842bb99be02231b3b47b117103982bf591f2962))
- **ui**: add top-bar account switcher, active-only search, pill QR tabs, and click-to-download media ([351b3b4](https://github.com/omidz4t/deltagram/commit/351b3b4e6baaba80102a3dd22da132488a152bde))

### Bug Fixes
- **ui**: show group sender avatars and use transparent app icons [skip ci] ([84bdaa7](https://github.com/omidz4t/deltagram/commit/84bdaa72d50110ce0ce0448ddfaeaeff8c15fe0a))

## 0.5.7 (2026-12-09)

### Bug Fixes
- **ci**: keep /usr/bin/swiftc shim on macOS so SDKROOT is resolved ([411bbde](https://github.com/omidz4t/deltagram/commit/411bbde349edb4fdffbb5a3b009ce7e68c37dc57))

## 0.5.6 (2026-12-09)

### Bug Fixes
- **macos**: invoke swift-stdlib-tool via xcrun and resolve real swiftc path ([0ad40c9](https://github.com/omidz4t/deltagram/commit/0ad40c941e62d952b8abe6bbb63db8bda10487e3))

## 0.5.5 (2026-12-09)

### Bug Fixes
- **ci**: prevent macOS clang swap thrashing (-j2) and enable ccache PCH content hashing ([158483d](https://github.com/omidz4t/deltagram/commit/158483d43a6fed052c1ecc677cab9a3b68a6e8bc))

## 0.5.4 (2026-12-09)

### Bug Fixes
- **ci**: honor DELTA_TEL_SOURCE_SHA in provenance and pin tg_owt for macOS ([e7b7929](https://github.com/omidz4t/deltagram/commit/e7b7929317b300ab413980aff5f5a81685248328))

## 0.5.3 (2026-12-09)

### Bug Fixes
- **ci**: pass release SHA for Linux provenance and add qtmultimedia/zxing-cpp on macOS ([920d9b7](https://github.com/omidz4t/deltagram/commit/920d9b7e7e00f22d3aac45f13143c004650830c9))

## 0.5.2 (2026-12-09)

### Bug Fixes
- **ci**: build and cache tlottie for macOS arm64 ([30f77e1](https://github.com/omidz4t/deltagram/commit/30f77e1e34f6e1f78351f9af6ae4ac48fde0aeb9))

## 0.5.1 (2026-12-09)

### Bug Fixes
- **release**: format tdesktop/changelog.txt dates as DD.MM.YY for appstream ([26c6947](https://github.com/omidz4t/deltagram/commit/26c6947537d6028a74061b5ab29ae4a3b1406061))

## 0.5.0 (2026-12-09)

### Features
- persist isolated account backend identity ([c6f3abc](https://github.com/omidz4t/deltagram/commit/c6f3abc8145f4476650cdf4bfe63f8f3aa21195f))
- show complete Core messages in a guarded viewer ([bd1ea60](https://github.com/omidz4t/deltagram/commit/bd1ea60cec099602243c14a21c45a378fb319b06))
- restore account-scoped Telegram alongside Core ([9215659](https://github.com/omidz4t/deltagram/commit/92156595145d5856bc8a4e1cd83438f65d526386))
- restore encrypted Chatmail backups with a passphrase ([95aabb5](https://github.com/omidz4t/deltagram/commit/95aabb5ded45b780b256221b9074e3635838bade))
- add private Chatmail file backup exports ([e8b9d74](https://github.com/omidz4t/deltagram/commit/e8b9d7424da35067fa658977e919faf5e6ecbb0e))
- add stickers, Lottie/WebM playback, KLIPY GIFs, GitHub updater, fast zstd startup, and Desktop import ([bda90d6](https://github.com/omidz4t/deltagram/commit/bda90d61c7b137396deca9a86b0af063e7b7c539))
- **ci**: add macOS arm64 auto-build and madmail-style automatic release versioning ([8b7bddb](https://github.com/omidz4t/deltagram/commit/8b7bddbb20bcc11be1a86d8a1579f8a547962ebf))

### Bug Fixes
- retain contact selection callbacks through picker closure ([44a91b5](https://github.com/omidz4t/deltagram/commit/44a91b59615ae48d5e48c6ddaf2594d8643341c2))
- **settings**: guard Core profiles from Telegram-only flows ([bf86616](https://github.com/omidz4t/deltagram/commit/bf8661673169e37727af19c77a99dc41d98a4f05))
- preserve sender identity across blocking controls ([b4db2f3](https://github.com/omidz4t/deltagram/commit/b4db2f3e047e1a7e50bfdb6ed486764dfd9f2913))
- resolve sender identities before opening Core chats ([c3fca1f](https://github.com/omidz4t/deltagram/commit/c3fca1fc297a2d66e67f65ddfc556e9707f07e93))
- **settings**: expose supported Core and local controls ([eafbca5](https://github.com/omidz4t/deltagram/commit/eafbca57ad256a1cb866b4dfb78f0d2db047f760))
- gate outgoing messages with Core permissions ([22bfd8f](https://github.com/omidz4t/deltagram/commit/22bfd8f54034f6c8f56fc888cd602eb0e554df65))
- complete failed Linux translation requests ([79b065b](https://github.com/omidz4t/deltagram/commit/79b065bffa5f410073b1b99e3e58879ad9cf7ce8))
- add Core request actions and tracked send permissions ([7e6bf1e](https://github.com/omidz4t/deltagram/commit/7e6bf1e0c8e762b18eb847570529731083e9643a))
- confirm request declines and await permission refresh ([35c6602](https://github.com/omidz4t/deltagram/commit/35c6602f7f1767c6a6f5b55ea3ed8303bd79c0d1))
- qualify deep-link settings factory types ([14878ed](https://github.com/omidz4t/deltagram/commit/14878ed340766ccf581b6a715a61eacf7fe535d3))
- preserve requests when opening contact conversations ([4b5e093](https://github.com/omidz4t/deltagram/commit/4b5e093b24221337cdfd7823d5ab7ad170dd8f56))
- describe Core local storage as an app cache ([a64895c](https://github.com/omidz4t/deltagram/commit/a64895c28a1edebe30cd05a1cb040b263a59c35e))
- notify only fresh Core incoming user messages ([cacc5ce](https://github.com/omidz4t/deltagram/commit/cacc5cef21a0435bdc5144d269b68954de0914bd))
- use Core group profiles, contact actions and search metadata ([5f86956](https://github.com/omidz4t/deltagram/commit/5f869561ee9303b14c068f81e471db64efea6493))
- include complete user type in group info ([2908654](https://github.com/omidz4t/deltagram/commit/2908654fb4585456ad1efdce14471507d98078b5))
- serialize profile setup and recover restored profile opening ([b6149db](https://github.com/omidz4t/deltagram/commit/b6149db03543076fd4a5c27f3d2979c60d27e8ac))
- retain isolated setup avatars until Core copies them ([450c8de](https://github.com/omidz4t/deltagram/commit/450c8deb257f283aeb9519f5f64ed85c28e16764))
- retry configured startup without creating another profile ([c7388c7](https://github.com/omidz4t/deltagram/commit/c7388c7070ca9b4394eb2c3be8906ded6d70d737))
- avoid recreating group sidebar for unchanged write access ([a19d9e2](https://github.com/omidz4t/deltagram/commit/a19d9e2973847d27dd02b649bca2f16b4a663719))
- lay out complete encryption information before presentation ([b9ad8b8](https://github.com/omidz4t/deltagram/commit/b9ad8b847e446facbbe0ea3b9766e0a4ce6f17ae))
- keep onboarding description clear of avatar controls ([6abce56](https://github.com/omidz4t/deltagram/commit/6abce56b0df4b907e1b4d9693f3b904a0118d0e1))
- gate releases on production Telegram API provenance ([d1075f1](https://github.com/omidz4t/deltagram/commit/d1075f1f58b34bccee1579df6b941b1bc1a08682))
- scope unsupported-feature copy to Chatmail profiles ([ce55638](https://github.com/omidz4t/deltagram/commit/ce556388565b49ef3a58971f92d73664787a93ec))
- retain unopened Core containers during account cleanup ([4c279a2](https://github.com/omidz4t/deltagram/commit/4c279a29dd0a0ea05530957a846915d8f319c029))
- keep Telegram freeze configuration off Core sessions ([3a630a0](https://github.com/omidz4t/deltagram/commit/3a630a003584a27241eeaf369b89f88c9ec2d338))
- preserve local passcodes while Core profiles open ([785aec6](https://github.com/omidz4t/deltagram/commit/785aec6cfb853c6e8b4297e084ac476cf25c7712))
- use typed account lookup after backend selection ([fd05ffa](https://github.com/omidz4t/deltagram/commit/fd05ffaa699d3356ef42296c28c8b7eb47afa5d0))
- compile mixed-account menus and session navigation ([8c41881](https://github.com/omidz4t/deltagram/commit/8c418819c4a924b826e855699adca7ffec44f59d))
- compile composer readiness and search QR callbacks ([95c4809](https://github.com/omidz4t/deltagram/commit/95c4809c931bd6247a22c4971982b90159cfbda0))
- retain authorization until Telegram backend selection ([ef0f9aa](https://github.com/omidz4t/deltagram/commit/ef0f9aa3d45def73041c1ddb4a6ed7dc5174f485))
- guard blocked contacts settings by profile ownership ([49332b3](https://github.com/omidz4t/deltagram/commit/49332b35905edc51f6e4fea48cb6994c70f6e00e))
- preserve Chatmail data during forgotten passcode recovery ([c4040af](https://github.com/omidz4t/deltagram/commit/c4040af402a110c815d5c91b88909060c8d57b56))
- discard stale deferred contact navigation ([6655483](https://github.com/omidz4t/deltagram/commit/66554837020cac96b209ee7dbe9cd76474b6a121))
- keep app running during Core backup export ([e781704](https://github.com/omidz4t/deltagram/commit/e78170490ebdd451557f29e61df10f48cb78fab3))
- serialize profile removal with backup export ([ef176e9](https://github.com/omidz4t/deltagram/commit/ef176e9bee45bde733f896b4b70dca5e45ed5cbd))
- retain Core RPC until backup export completes ([9714b03](https://github.com/omidz4t/deltagram/commit/9714b0395beaa9ef260ee64fafe2b2f1634bc082))
- release retained RPCs after dispatch unwinds ([1fea603](https://github.com/omidz4t/deltagram/commit/1fea6039a1a4e4097801daaf7d627e66edce7ec0))
- keep backend selection visible and country lookup scoped ([227cfc4](https://github.com/omidz4t/deltagram/commit/227cfc4ada67d60b3c2879984cf5d80a64a62871))
- identify Deltagram accurately in Telegram welcome ([9329c78](https://github.com/omidz4t/deltagram/commit/9329c7801450543274ac11ff7a1002c39d9154d2))
- **ci**: allow Delta Chat release builds without Telegram API secrets ([3a884a9](https://github.com/omidz4t/deltagram/commit/3a884a90b0342a89af003bd923ba13a8d8e9e705))

### Performance
- **ci**: use pinned prebuilt chatmail/core v2.69.0 instead of compiling Core ([ee2ef76](https://github.com/omidz4t/deltagram/commit/ee2ef761e29e88c9db417761c89b5469c0da8a82))
- **ci**: cache packaging runtime and parallelize CI steps, plus sticker/GIF save, icons, and big-DB optimizations ([22f6930](https://github.com/omidz4t/deltagram/commit/22f6930a31da741e9606285f0fa969df73991f93))
- **ci**: skip SDK deletion when runner already has >=25GB free ([011610c](https://github.com/omidz4t/deltagram/commit/011610ca9253d9e7a6ae8a1a0b8477d5b4048aec))
- **ci**: publish release directly from build job without 1.5GB artifact round-trip ([f00747a](https://github.com/omidz4t/deltagram/commit/f00747aeaa0a47833ce71efa67cd01d398874cb9))

## 0.2.1 (2026-10-07)

- **fix**: restore desktop cursor themes on Linux (`384ea9f`)
- **fix**: open the profile editor directly from account settings (`001fee5`)
- **fix**: restore native voice message playback (`2e8586b`)
- **fix**: open channel photos in the native viewer

## 0.2.0 (2026-10-07)

- **fix**: enable invite QR scanning (`faf9a73`)
- **fix**: speed up portable startup (`747fe31`)
- **fix**: keep general wallpapers local and persistent (`da82f5f`)
- **fix**: name release artifacts after Deltagram (`9d742b3`)
- **fix**: adapt channel profiles to window size (`d494eb1`)
- **fix**: preserve forward labels and refresh read indicators (`5c20f7f`)
- **feat**: add an experimental profile sidebar (`ba17dc6`)
- **fix**: hide unfinished profiles from account menus (`fdbc83c`)

## 0.1.0 (2026-10-07)

- Initial experimental release of the native Qt client with Chatmail Core.
- Profile photos, video attachments, forwarding and delivery indicators.
- Reproducible local builds and automated Linux release packaging.

Earlier Telegram donor changes remain in `tdesktop/changelog.txt`.
