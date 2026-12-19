import adapter from '@sveltejs/adapter-static';

/** @type {import('@sveltejs/kit').Config} */
const config = {
	compilerOptions: {
		runes: ({ filename }) => (filename.split(/[/\\]/).includes('node_modules') ? undefined : true)
	},
	kit: {
		paths: {
			base: process.env.BASE_PATH || ''
		},
		adapter: adapter({
			fallback: '404.html'
		}),
		prerender: {
			handleHttpError: ({ status, message }) => {
				if (status === 404) return;
				throw new Error(message);
			},
			handleMissingId: 'ignore'
		}
	}
};

export default config;
