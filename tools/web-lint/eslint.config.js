// Lints the /schedule page's scripts (components/viv_schedule/web). Paths are from the repository root (npm run lint goes there).
import js from '@eslint/js';
import sonarjs from 'eslint-plugin-sonarjs';
import globals from 'globals';

export default [
  { ...js.configs.recommended, files: ['components/viv_schedule/web/**/*.js'] },
  // SonarSource's own rules: the SonarQube JavaScript analysis, run locally (no server needed).
  { ...sonarjs.configs.recommended, files: ['components/viv_schedule/web/**/*.js'] },
  {
    files: ['components/viv_schedule/web/**/*.js'],
    languageOptions: {
      ecmaVersion: 2022,
      sourceType: 'module',
      globals: globals.browser,
    },
    rules: {
      'no-alert': 'error',
      'no-console': 'error',
      'no-implied-eval': 'error',
      'no-new-func': 'error',
      'no-param-reassign': 'off',
      'no-restricted-properties': [
        'error',
        { property: 'innerHTML', message: 'Build elements with dom.js h() instead of HTML strings.' },
        { property: 'outerHTML', message: 'Build elements with dom.js h() instead of HTML strings.' },
        { property: 'insertAdjacentHTML', message: 'Build elements with dom.js h() instead of HTML strings.' },
      ],
      'no-restricted-syntax': [
        'error',
        { selector: "CallExpression[callee.property.name='setAttribute'][arguments.0.value='style']", message: 'Use a class in style.css.' },
      ],
      'prefer-const': 'error',
      eqeqeq: ['error', 'smart'],
      curly: ['error', 'multi-line'],
    },
  },
];
