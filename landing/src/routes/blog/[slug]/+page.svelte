<script>
	import { base } from '$app/paths';
	import { renderPostBody } from '$lib/blog.js';

	let { data } = $props();
	const post = $derived(data.post);
</script>

<svelte:head>
	<title>{post.title} — Deltagram Blog</title>
	<meta name="description" content={post.excerpt} />
</svelte:head>

<section class="tg-rel-hero">
	<div class="tg-container tg-article-container">
		<a href="{base}/blog" class="tg-rel-back">
			<svg viewBox="0 0 24 24" width="16" height="16" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
				<path d="M10.5 19.5 3 12m0 0 7.5-7.5M3 12h18" />
			</svg>
			<span>All Articles</span>
		</a>

		<div class="tg-blog-meta" style="margin-bottom: 12px;">
			<span class="tg-meta-pill">{post.tag}</span>
			<time datetime={post.date}>{post.date}</time>
			<span aria-hidden="true">·</span>
			<span>{post.readTime}</span>
		</div>

		<h1 class="tg-rel-title">{post.title}</h1>
		<p class="tg-rel-subtitle" style="margin-bottom: 24px;">{post.excerpt}</p>

		<div class="tg-article-hero-img">
			<img src="{base}{post.image}" alt={post.imageAlt} />
		</div>
	</div>
</section>

<section class="tg-section tg-section-alt tg-rel-section">
	<div class="tg-container tg-article-container">
		<article class="tg-rel-card tg-article-prose">
			{@html renderPostBody(post.body, base)}
		</article>
	</div>
</section>
