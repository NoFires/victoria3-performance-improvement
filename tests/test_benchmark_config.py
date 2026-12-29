"""Validate scheduler samples and graphics settings using isolated benchmark archives."""

import json
from pathlib import Path
import tempfile
import unittest

import benchmark_config as config
import compare
from tests.test_compare_custom import engine_row, make_run
import v3


class BenchmarkConfigTests(unittest.TestCase):
    def setUp(self):
        self.folder = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.meta = make_run(self.folder, True)
        self.settings = self.folder / 'input_settings.json'
        self.settings.write_text(json.dumps({'Graphics': {
            'display_mode': 'borderless_fullscreen', 'setting_framerate_cap': 'off', 'vsync': True,
            'adapter': 'private device'}}))
        self.meta.update(config.input_config(self.folder, tuned=True, vulkan=False),
                         visible=True, settings_sha256=v3.digest(self.settings),
                         taskthreads_requested=14, taskthreads=14, cpus=24,
                         worker_counts={'normal': 12, 'below_normal': 5})
        self.meta['command'].append('-taskthreads=14')
        (self.folder / 'logs/debug.4.log').write_text(
            '[12:00:00][pdx_task.cpp:87]: Spawning 12 normal worker threads\n'
            '[12:00:00][pdx_task.cpp:88]: Spawning 5 below normal worker threads\n')
        self.engine = self.folder / 'engine.csv'
        rows = []
        for count in [0, 2, 4, 0]:
            row = engine_row()
            row[3] = str(count)
            rows.append(','.join(row))
        self.engine.write_text('\n'.join(rows))
        config.capture_observations(self.folder, self.meta)

    def test_rebuild_from_original_settings_and_all_samples(self):
        (self.folder / 'pdx_settings.json').write_text('{"Graphics":{"vsync":false}}')
        (self.folder / 'logs/debug.old.log').write_text('gfx_vk_master_context.cpp Selected device: old\n')
        stats, _ = compare.inspect_run(self.folder, self.meta)
        self.assertIs(stats['vsync'], True)
        self.assertEqual(stats['fps_cap'], 'off')
        self.assertEqual(stats['display_mode'], 'borderless_fullscreen')
        self.assertEqual(stats['scheduler_samples'], 4)
        self.assertEqual(stats['scheduler_active_samples'], 2)
        self.assertEqual(stats['max_ideal_cores'], 4)
        self.assertNotIn('private device', json.dumps(stats))
        self.engine.write_text(self.engine.read_text().split('\n', 1)[1])
        with self.assertRaisesRegex(ValueError, 'configuration'):
            compare.inspect_run(self.folder, self.meta)

    def test_no_inferred_defaults_or_arbitrary_strings(self):
        self.settings.write_text('{"Graphics":{"vsync":0,"display_mode":"private","setting_framerate_cap":"private"}}')
        result = config.input_config(self.folder, tuned=False, vulkan=False)
        for key in ('vsync', 'display_mode', 'fps_cap'):
            self.assertIsNone(result[key])
        with self.assertRaises(ValueError):
            compare.inspect_run(self.folder, self.meta)

    def test_conflicts_and_missing_fields(self):
        for key, val in (('vsync', 1), ('display_mode', None), ('fps_cap', '60'), ('vulkan_requested', True),
                         ('renderer', 'Vulkan'), ('scheduler_requested', 'off'), ('scheduler_active_samples', 1),
                         ('max_ideal_cores', 5), ('scheduler_samples', 3), ('visible', 1)):
            with self.subTest(key=key), self.assertRaises(ValueError):
                compare.inspect_run(self.folder, self.meta | {key: val})
        for key in ('display_mode', 'scheduler_samples', 'worker_counts'):
            with self.subTest(missing=key), self.assertRaises(ValueError):
                compare.inspect_run(self.folder, {k: v for k, v in self.meta.items() if k != key})

    def test_no_scheduler_evidence_or_wrong_pid(self):
        self.engine.write_text(','.join(engine_row()[:9]))
        with self.assertRaisesRegex(ValueError, 'Incomplete scheduler'):
            config.capture_observations(self.folder, self.meta.copy())
        for column, value in ((3, '0'), (3, '-1'), (0, '999'), (8, '0')):
            row = engine_row()
            row[column] = value
            self.engine.write_text(','.join(row))
            with self.subTest(column=column, value=value), self.assertRaises(ValueError):
                config.capture_observations(self.folder, self.meta.copy())

    def test_thread_metadata_cannot_downgrade_to_legacy(self):
        partial = self.meta.copy()
        for key in (*config.RENDER_FIELDS, 'renderer', 'scheduler_requested', *config.SAMPLE_FIELDS):
            del partial[key]
        with self.assertRaisesRegex(ValueError, 'configuration'):
            compare.inspect_run(self.folder, partial)

    def test_renderer_requires_matching_messages(self):
        dx = '[00:00:03][gfx_dx11_master_context.cpp:149]: Selected adapter: private\n'
        vk = '[00:00:04][gfx_vk_master_context.cpp:20]: Selected device: private\n'
        self.assertEqual(config.selected_renderer(vk), 'Vulkan')
        self.assertEqual(config.selected_renderer(dx), 'DX11')
        self.assertIsNone(config.selected_renderer('gfx_vk_master_context.cpp\nSelected device: private\n'))
        with self.assertRaisesRegex(ValueError, 'Conflicting renderer'):
            config.selected_renderer(dx + vk)
        with self.assertRaisesRegex(ValueError, 'graphics backend'):
            config.capture_observations(self.folder, self.meta | dict(vulkan_requested=True))
        log = self.folder / 'logs/debug.log'
        log.write_text(log.read_text().replace('gfx_dx11_master_context.cpp Selected adapter:\n', vk))
        self.meta['vulkan_requested'] = True
        self.meta['command'].append('-vulkan')
        config.capture_observations(self.folder, self.meta)
        stats, _ = compare.inspect_run(self.folder, self.meta)
        self.assertEqual(stats['renderer'], 'Vulkan')
