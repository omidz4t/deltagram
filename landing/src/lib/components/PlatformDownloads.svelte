<script>
	import { base } from '$app/paths';
	import { formatBytes, getPlatformDownloads } from '$lib/releases.js';

	let { release } = $props();
	const dl = $derived(getPlatformDownloads(release));
</script>

<div class="tg-plat-downloads">
	<!-- Auto-update info callout -->
	<div class="tg-autoupdate-note" role="note">
		<svg viewBox="0 0 24 24" width="18" height="18" fill="none" stroke="currentColor" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
			<path d="M16.023 9.348h4.992v-.001M2.985 19.644v-4.992m0 0h4.992m-4.993 0 3.181 3.183a8.25 8.25 0 0 0 13.803-3.7M4.031 9.865a8.25 8.25 0 0 1 13.803-3.7l3.181 3.182m0-4.991v4.99" />
		</svg>
		<p>
			<strong>Built-in auto-updates:</strong> The portable Linux binary supports automatic in-app updates. System packages (<code>.deb</code>, Arch <code>.pkg.tar.zst</code>, and <code>.rpm</code>) do <strong>not</strong> support built-in auto-updates — update them by installing the newer package.
		</p>
	</div>

	<div class="tg-plat-grid">
		<!-- Linux -->
		<div class="tg-plat-box tg-plat-linux">
			<div class="tg-plat-head">
				<span class="tg-plat-icon" aria-hidden="true">
					<svg viewBox="0 0 24 24" width="18" height="18" fill="currentColor">
						<path d="M12.504 0c-.155 0-.315.008-.48.021-4.226.333-3.105 4.807-3.17 6.298-.076 1.092-.3 1.953-1.05 3.02-.885 1.051-2.127 2.75-2.716 4.521-.278.832-.41 1.684-.287 2.489a.424.424 0 00-.11.135c-.26.268-.45.6-.663.839-.199.199-.485.267-.797.4-.313.136-.658.269-.864.68-.09.189-.136.394-.132.602 0 .199.027.4.055.536.058.399.116.728.04.97-.249.68-.28 1.145-.106 1.484.174.334.535.47.94.601.81.2 1.91.135 2.774.6.926.466 1.866.67 2.616.47.526-.116.97-.464 1.208-.946.587-.003 1.23-.269 2.26-.334.699-.058 1.574.267 2.577.2.025.134.063.198.114.333l.003.003c.391.778 1.113 1.132 1.884 1.071.771-.06 1.592-.536 2.257-1.306.631-.765 1.683-1.084 2.378-1.503.348-.199.629-.469.649-.853.023-.4-.2-.811-.714-1.376v-.097l-.003-.003c-.17-.2-.25-.535-.338-.926-.085-.401-.182-.786-.492-1.046h-.003c-.059-.054-.123-.067-.188-.135a.357.357 0 00-.19-.064c.431-1.278.264-2.55-.173-3.694-.533-1.41-1.465-2.638-2.175-3.483-.796-1.005-1.576-1.957-1.56-3.368.026-2.152.236-6.133-3.544-6.139z" />
					</svg>
				</span>
				<strong>Linux (x86_64)</strong>
			</div>

			<div class="tg-plat-items">
				{#if dl.linux.portable}
					<a
						class="tg-dl-row is-recommended"
						href={dl.linux.portable.browser_download_url}
						target="_blank"
						rel="noopener noreferrer"
					>
						<div class="tg-dl-row-main">
							<svg viewBox="0 0 24 24" width="16" height="16" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
								<path d="M3 16.5v2.25A2.25 2.25 0 0 0 5.25 21h13.5A2.25 2.25 0 0 0 21 18.75V16.5M16.5 12 12 16.5m0 0L7.5 12m4.5 4.5V3" />
							</svg>
							<div>
								<div class="tg-dl-row-title">Portable Binary</div>
								<div class="tg-dl-row-file">{dl.linux.portable.name}</div>
							</div>
						</div>
						<div class="tg-dl-row-right">
							<span class="tg-badge-auto">Auto-update</span>
							{#if dl.linux.portable.size}
								<span class="tg-asset-size">{formatBytes(dl.linux.portable.size)}</span>
							{/if}
						</div>
					</a>
				{/if}

				{#if dl.linux.tarball && dl.linux.tarball.name !== dl.linux.portable?.name}
					<a
						class="tg-dl-row"
						href={dl.linux.tarball.browser_download_url}
						target="_blank"
						rel="noopener noreferrer"
					>
						<div class="tg-dl-row-main">
							<svg viewBox="0 0 24 24" width="16" height="16" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
								<path d="M3 16.5v2.25A2.25 2.25 0 0 0 5.25 21h13.5A2.25 2.25 0 0 0 21 18.75V16.5M16.5 12 12 16.5m0 0L7.5 12m4.5 4.5V3" />
							</svg>
							<div>
								<div class="tg-dl-row-title">Portable Archive (.tar.gz)</div>
								<div class="tg-dl-row-file">{dl.linux.tarball.name}</div>
							</div>
						</div>
						<div class="tg-dl-row-right">
							<span class="tg-badge-auto">Auto-update</span>
							{#if dl.linux.tarball.size}
								<span class="tg-asset-size">{formatBytes(dl.linux.tarball.size)}</span>
							{/if}
						</div>
					</a>
				{/if}

				{#each dl.linux.packages as pkg}
					<a
						class="tg-dl-row"
						href={pkg.asset.browser_download_url}
						target="_blank"
						rel="noopener noreferrer"
					>
						<div class="tg-dl-row-main">
							<svg viewBox="0 0 24 24" width="16" height="16" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
								<path d="M3 16.5v2.25A2.25 2.25 0 0 0 5.25 21h13.5A2.25 2.25 0 0 0 21 18.75V16.5M16.5 12 12 16.5m0 0L7.5 12m4.5 4.5V3" />
							</svg>
							<div>
								<div class="tg-dl-row-title">{pkg.label} ({pkg.ext})</div>
								<div class="tg-dl-row-file">{pkg.asset.name}</div>
							</div>
						</div>
						<div class="tg-dl-row-right">
							<span class="tg-badge-manual">No auto-update</span>
							{#if pkg.asset.size}
								<span class="tg-asset-size">{formatBytes(pkg.asset.size)}</span>
							{/if}
						</div>
					</a>
				{/each}
			</div>
		</div>

		<!-- macOS & Windows Column -->
		<div class="tg-plat-side">
			<!-- macOS -->
			<div class="tg-plat-box">
				<div class="tg-plat-head">
					<span class="tg-plat-icon" aria-hidden="true">
						<svg viewBox="0 0 24 24" width="17" height="17" fill="currentColor">
							<path d="M12.152 6.896c-.948 0-2.415-1.078-3.96-1.04-2.04.027-3.91 1.183-4.961 3.014-2.117 3.675-.546 9.103 1.519 12.09 1.013 1.454 2.208 3.09 3.792 3.039 1.52-.065 2.09-.987 3.935-.987 1.831 0 2.35.987 3.96.948 1.637-.026 2.676-1.48 3.676-2.948 1.156-1.688 1.636-3.325 1.662-3.415-.039-.013-3.182-1.221-3.22-4.857-.026-3.04 2.48-4.494 2.597-4.559-1.429-2.09-3.623-2.324-4.39-2.376-2-.156-3.675 1.09-4.61 1.09zM15.53 3.83c.843-1.012 1.4-2.427 1.245-3.83-1.207.052-2.662.805-3.532 1.818-.78.896-1.454 2.338-1.273 3.714 1.338.104 2.715-.688 3.559-1.701" />
						</svg>
					</span>
					<strong>macOS (Apple Silicon)</strong>
					{#if dl.macos.available && !dl.macos.fromLatest}
						<span class="tg-badge-ver">{dl.macos.tag}</span>
					{/if}
				</div>

				{#if dl.macos.available}
					<a
						class="tg-dl-row"
						href={dl.macos.asset.browser_download_url}
						target="_blank"
						rel="noopener noreferrer"
					>
						<div class="tg-dl-row-main">
							<svg viewBox="0 0 24 24" width="16" height="16" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
								<path d="M3 16.5v2.25A2.25 2.25 0 0 0 5.25 21h13.5A2.25 2.25 0 0 0 21 18.75V16.5M16.5 12 12 16.5m0 0L7.5 12m4.5 4.5V3" />
							</svg>
							<div>
								<div class="tg-dl-row-title">macOS Disk Image (.dmg)</div>
								<div class="tg-dl-row-file">{dl.macos.asset.name}</div>
							</div>
						</div>
						<div class="tg-dl-row-right">
							{#if dl.macos.asset.size}
								<span class="tg-asset-size">{formatBytes(dl.macos.asset.size)}</span>
							{/if}
						</div>
					</a>
					{#if !dl.macos.fromLatest}
						<p class="tg-plat-hint">
							Latest published macOS DMG is from <a href="{base}/releases/{dl.macos.tag}">{dl.macos.tag}</a>.
						</p>
					{/if}
				{:else}
					<a
						class="tg-dl-row"
						href={dl.macos.releaseUrl}
						target="_blank"
						rel="noopener noreferrer"
					>
						<div class="tg-dl-row-main">
							<svg viewBox="0 0 24 24" width="16" height="16" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
								<path d="M13.5 6H5.25A2.25 2.25 0 0 0 3 8.25v10.5A2.25 2.25 0 0 0 5.25 21h10.5A2.25 2.25 0 0 0 18 18.75V10.5m-10.5 6L21 3m0 0h-5.25M21 3v5.25" />
							</svg>
							<div>
								<div class="tg-dl-row-title">macOS Builds on GitHub</div>
								<div class="tg-dl-row-file">Check GitHub Releases</div>
							</div>
						</div>
					</a>
				{/if}
			</div>

			<!-- Windows -->
			<div class="tg-plat-box">
				<div class="tg-plat-head">
					<span class="tg-plat-icon" aria-hidden="true">
						<svg viewBox="0 0 24 24" width="16" height="16" fill="currentColor">
							<path d="M0,0H11.377V11.372H0ZM12.623,0H24V11.372H12.623ZM0,12.623H11.377V24H0Zm12.623,0H24V24H12.623" />
						</svg>
					</span>
					<strong>Windows (x64)</strong>
					{#if dl.windows.available && !dl.windows.fromLatest}
						<span class="tg-badge-ver">{dl.windows.tag}</span>
					{:else if !dl.windows.available}
						<span class="tg-badge-manual">CI Builds</span>
					{/if}
				</div>

				{#if dl.windows.available}
					<a
						class="tg-dl-row"
						href={dl.windows.asset.browser_download_url}
						target="_blank"
						rel="noopener noreferrer"
					>
						<div class="tg-dl-row-main">
							<svg viewBox="0 0 24 24" width="16" height="16" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
								<path d="M3 16.5v2.25A2.25 2.25 0 0 0 5.25 21h13.5A2.25 2.25 0 0 0 21 18.75V16.5M16.5 12 12 16.5m0 0L7.5 12m4.5 4.5V3" />
							</svg>
							<div>
								<div class="tg-dl-row-title">Windows x64 Portable</div>
								<div class="tg-dl-row-file">{dl.windows.asset.name}</div>
							</div>
						</div>
						<div class="tg-dl-row-right">
							{#if dl.windows.asset.size}
								<span class="tg-asset-size">{formatBytes(dl.windows.asset.size)}</span>
							{/if}
						</div>
					</a>
				{:else}
					<a
						class="tg-dl-row"
						href={dl.windows.releaseUrl}
						target="_blank"
						rel="noopener noreferrer"
					>
						<div class="tg-dl-row-main">
							<svg viewBox="0 0 24 24" width="16" height="16" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
								<path d="M13.5 6H5.25A2.25 2.25 0 0 0 3 8.25v10.5A2.25 2.25 0 0 0 5.25 21h10.5A2.25 2.25 0 0 0 18 18.75V10.5m-10.5 6L21 3m0 0h-5.25M21 3v5.25" />
							</svg>
							<div>
								<div class="tg-dl-row-title">Windows x64 Portable ZIP</div>
								<div class="tg-dl-row-file">View Windows CI builds on GitHub</div>
							</div>
						</div>
					</a>
					<p class="tg-plat-hint">
						Windows x64 portable ZIP builds are produced via GitHub Actions; direct download links appear here automatically once uploaded to a release.
					</p>
				{/if}
			</div>
		</div>
	</div>
</div>
