<script>
	import { base } from '$app/paths';
	import PlatformDownloads from '$lib/components/PlatformDownloads.svelte';
	import {
		releases,
		latestRelease,
		formatDate,
		formatBytes,
		getSortedAssets,
		renderReleaseBody
	} from '$lib/releases.js';

	let searchQuery = $state('');
	let activeFilter = $state('all');

	const filteredReleases = $derived.by(() => {
		const q = searchQuery.trim().toLowerCase();
		return releases.filter((rel) => {
			const bodyLower = (rel.body || '').toLowerCase();
			if (activeFilter === 'feature' && !bodyLower.includes('### features')) return false;
			if (activeFilter === 'fix' && !bodyLower.includes('### bug fixes')) return false;
			if (!q) return true;
			const hay = `${rel.tag_name} ${rel.name || ''} ${formatDate(rel.published_at)} ${rel.body || ''}`.toLowerCase();
			return hay.includes(q);
		});
	});
</script>

<svelte:head>
	<title>Releases — Deltagram</title>
	<meta
		name="description"
		content="Deltagram release history, changelogs, and downloadable builds for Linux (Portable, .deb, Arch, .rpm), macOS, and Windows."
	/>
</svelte:head>

<section class="tg-rel-hero">
	<div class="tg-container tg-rel-container">
		<div class="tg-rel-eyebrow">
			<svg viewBox="0 0 24 24" width="16" height="16" fill="none" stroke="currentColor" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
				<path d="M9.568 3H5.25A2.25 2.25 0 0 0 3 5.25v4.318c0 .597.237 1.17.659 1.591l9.581 9.581c.699.699 1.78.872 2.607.33a18.095 18.095 0 0 0 5.223-5.223c.542-.827.369-1.908-.33-2.607L11.16 3.66A2.25 2.25 0 0 0 9.568 3Z" />
				<path d="M6 6h.008v.008H6V6Z" />
			</svg>
			<span>Version History &amp; Downloads</span>
		</div>

		<h1 class="tg-rel-title">Deltagram Releases</h1>
		<p class="tg-rel-subtitle">
			Every release, changelog, and downloadable build for Linux (Portable, Debian/Ubuntu <code>.deb</code>, Arch <code>.pkg.tar.zst</code>, Fedora <code>.rpm</code>), macOS, and Windows.
		</p>

		{#if latestRelease}
			<div class="tg-latest-card">
				<div class="tg-latest-top">
					<div>
						<div class="tg-latest-badges">
							<a href="{base}/releases/{latestRelease.tag_name}" class="tg-meta-pill">{latestRelease.tag_name}</a>
							<span class="tg-latest-pill">Latest Release</span>
							<time class="tg-rel-date" datetime={formatDate(latestRelease.published_at)}>
								{formatDate(latestRelease.published_at)}
							</time>
						</div>
						<h2 class="tg-latest-heading">
							{latestRelease.name && latestRelease.name !== latestRelease.tag_name
								? latestRelease.name
								: `Deltagram ${latestRelease.tag_name}`}
						</h2>
					</div>

					<div class="tg-latest-actions">
						<a
							href={latestRelease.html_url}
							class="tg-btn-secondary"
							target="_blank"
							rel="noopener noreferrer"
						>
							<span>GitHub Releases</span>
							<svg class="tg-btn-trailing-icon" viewBox="0 0 24 24" width="16" height="16" fill="none" stroke="currentColor" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
								<path d="M13.5 6H5.25A2.25 2.25 0 0 0 3 8.25v10.5A2.25 2.25 0 0 0 5.25 21h10.5A2.25 2.25 0 0 0 18 18.75V10.5m-10.5 6L21 3m0 0h-5.25M21 3v5.25" />
							</svg>
						</a>
					</div>
				</div>

				<PlatformDownloads release={latestRelease} />
			</div>
		{/if}
	</div>
</section>

<section class="tg-section tg-section-alt tg-rel-section">
	<div class="tg-container tg-rel-container">
		<div class="tg-rel-toolbar">
			<div class="tg-search-wrap">
				<svg class="tg-search-icon" viewBox="0 0 24 24" width="18" height="18" fill="none" stroke="currentColor" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
					<path d="m21 21-5.197-5.197m0 0A7.5 7.5 0 1 0 5.196 5.196a7.5 7.5 0 0 0 10.607 10.607Z" />
				</svg>
				<input
					type="search"
					class="tg-search-input"
					bind:value={searchQuery}
					placeholder="Search versions or changes (e.g. webxdc, voice, calls, madmail)..."
					aria-label="Search releases"
				/>
			</div>

			<div class="tg-filter-pills" role="group" aria-label="Filter releases">
				<button
					type="button"
					class="tg-pill-tab"
					class:is-active={activeFilter === 'all'}
					onclick={() => (activeFilter = 'all')}
				>
					All
				</button>
				<button
					type="button"
					class="tg-pill-tab"
					class:is-active={activeFilter === 'feature'}
					onclick={() => (activeFilter = 'feature')}
				>
					Features
				</button>
				<button
					type="button"
					class="tg-pill-tab"
					class:is-active={activeFilter === 'fix'}
					onclick={() => (activeFilter = 'fix')}
				>
					Fixes
				</button>
			</div>
		</div>

		<div class="tg-rel-status" aria-live="polite">
			{#if filteredReleases.length === releases.length}
				Showing {filteredReleases.length} releases
			{:else}
				Showing {filteredReleases.length} of {releases.length} releases
			{/if}
		</div>

		<div class="tg-rel-list">
			{#if filteredReleases.length === 0}
				<div class="tg-rel-empty">
					<p>No releases match "<strong>{searchQuery}</strong>".</p>
				</div>
			{:else}
				{#each filteredReleases as rel}
					{@const sortedAssets = getSortedAssets(rel)}
					<article class="tg-rel-card" id={rel.tag_name}>
						<header class="tg-rel-card-head">
							<div class="tg-rel-card-meta">
								<h2 class="tg-rel-version">
									<a href="{base}/releases/{rel.tag_name}">{rel.tag_name}</a>
								</h2>
								{#if rel.tag_name === latestRelease?.tag_name}
									<span class="tg-latest-pill">Latest</span>
								{/if}
								<time class="tg-rel-date" datetime={formatDate(rel.published_at)}>
									{formatDate(rel.published_at)}
								</time>
							</div>

							<a
								class="tg-rel-gh-link"
								href={rel.html_url}
								target="_blank"
								rel="noopener noreferrer"
							>
								<span>View on GitHub</span>
								<svg viewBox="0 0 24 24" width="15" height="15" fill="none" stroke="currentColor" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
									<path d="M13.5 6H5.25A2.25 2.25 0 0 0 3 8.25v10.5A2.25 2.25 0 0 0 5.25 21h10.5A2.25 2.25 0 0 0 18 18.75V10.5m-10.5 6L21 3m0 0h-5.25M21 3v5.25" />
								</svg>
							</a>
						</header>

						<div class="tg-rel-markdown">
							{@html renderReleaseBody(rel.body)}
						</div>

						{#if sortedAssets.length > 0}
							<details class="tg-rel-assets">
								<summary>
									<span>Download Assets ({sortedAssets.length})</span>
									<svg class="tg-faq-chevron" viewBox="0 0 24 24" width="16" height="16" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
										<path d="m19.5 8.25-7.5 7.5-7.5-7.5" />
									</svg>
								</summary>
								<div class="tg-assets-list">
									{#each sortedAssets as asset}
										<a
											class="tg-asset-link"
											href={asset.browser_download_url}
											target="_blank"
											rel="noopener noreferrer"
										>
											<span class="tg-asset-name">
												<svg viewBox="0 0 24 24" width="15" height="15" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
													<path d="M3 16.5v2.25A2.25 2.25 0 0 0 5.25 21h13.5A2.25 2.25 0 0 0 21 18.75V16.5M16.5 12 12 16.5m0 0L7.5 12m4.5 4.5V3" />
												</svg>
												<span>{asset.name}</span>
											</span>
											<span class="tg-dl-row-right">
												{#if asset.badge}
													<span
														class:tg-badge-auto={asset.badgeType === 'auto'}
														class:tg-badge-manual={asset.badgeType === 'manual'}
														class:tg-badge-ver={asset.badgeType === 'platform'}
													>
														{asset.badge}
													</span>
												{/if}
												{#if asset.size}
													<span class="tg-asset-size">{formatBytes(asset.size)}</span>
												{/if}
											</span>
										</a>
									{/each}
								</div>
							</details>
						{/if}
					</article>
				{/each}
			{/if}
		</div>
	</div>
</section>
