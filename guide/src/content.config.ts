import { defineCollection } from 'astro:content';
import { glob } from 'astro/loaders';
import { z } from 'astro/zod';
import { docsSchema } from '@astrojs/starlight/schema';
import { HANDBOOK_KINDS } from './scripts/handbook';

export const collections = {
  docs: defineCollection({
    // Starlight's docsLoader() without the agent rules files, which are no pages
    // (handbook/D-45; tools/guide.py RULES_FILES).
    loader: glob({
      base: './src/content/docs',
      pattern: ['**/[^_]*.{md,mdx}', '!**/{CLAUDE,AGENTS}.md'],
    }),
    schema: docsSchema({
      extend: z.object({
        /** What a handbook page is (handbook/D-40). tools/guide.py requires it there. */
        kind: z.enum(HANDBOOK_KINDS).optional(),
        /** The repository paths a handbook page describes (handbook/D-11). */
        sources: z.array(z.string()).nonempty().optional(),
      }),
    }),
  }),
};
