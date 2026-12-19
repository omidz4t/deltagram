import { error } from '@sveltejs/kit';
import { posts, findPostBySlug } from '$lib/blog.js';

export function entries() {
	return posts.map((post) => ({ slug: post.slug }));
}

export function load({ params }) {
	const post = findPostBySlug(params.slug);
	if (!post) {
		error(404, `Blog post "${params.slug}" not found`);
	}
	return { post };
}
