"""macOS bundle link checks, using synthetic load commands so they run anywhere."""
from pathlib import Path
import plistlib
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import macos_bundle

RNNOISE = '/Users/runner/work/_temp/macos-libs/local/rnnoise/lib/librnnoise.0.dylib'
QTCORE = 'QtCore.framework/Versions/A/QtCore'

OTOOL = f'''\
libfoo.dylib:
Load command 3
          cmd LC_ID_DYLIB
      cmdsize 88
         name /opt/homebrew/opt/foo/lib/libfoo.dylib (offset 24)
Load command 12
          cmd LC_LOAD_DYLIB
      cmdsize 112
         name {RNNOISE} (offset 24)
   time stamp 2 Wed Dec 31 18:00:02 1969
Load command 13
          cmd LC_LOAD_WEAK_DYLIB
      cmdsize 56
         name /usr/lib/libSystem.B.dylib (offset 24)
Load command 14
          cmd LC_RPATH
      cmdsize 48
         path @executable_path/../Frameworks (offset 12)
'''


class MacosBundleTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.commands = {}
        self.app = self.root / 'Deltagram.app'
        self.main = self.add('MacOS/Telegram')
        self.write_info(macos_bundle.IDENTIFIER)

    def write_info(self, identifier):
        with (self.app / 'Contents/Info.plist').open('wb') as plist:
            plistlib.dump({'CFBundleExecutable': 'Telegram',
                           'CFBundleIdentifier': identifier}, plist)

    def add(self, name):
        path = self.app / 'Contents' / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(bytes.fromhex('cffaedfe'))
        self.commands[path] = ([], [])
        return path

    def unresolved(self, deps, rpaths=(), binary=None):
        self.commands[binary or self.main] = (list(deps), list(rpaths))
        return [dep for _, dep in macos_bundle.unresolved(self.app, self.commands)]

    def test_parse_skips_the_library_id(self):
        self.assertEqual(macos_bundle.parse_load_commands(OTOOL), (
            [RNNOISE, '/usr/lib/libSystem.B.dylib'], ['@executable_path/../Frameworks']))

    def test_relink_covers_every_build_machine_prefix(self):
        self.add('Frameworks/librnnoise.0.dylib')
        self.add('Frameworks/libopus.0.dylib')
        self.add('Frameworks/' + QTCORE)
        homebrew = '/opt/homebrew/opt/opus/lib/libopus.0.dylib'
        qt = '/opt/homebrew/opt/qtbase/lib/' + QTCORE
        changes, missing = macos_bundle.plan_relink(self.app, [
            RNNOISE, homebrew, qt, '/usr/lib/libz.1.dylib',
            '/System/Library/Frameworks/AppKit.framework/Versions/C/AppKit',
            '@executable_path/../Frameworks/libopus.0.dylib'])
        prefix = '@executable_path/../Frameworks/'
        self.assertEqual(changes, [(RNNOISE, prefix + 'librnnoise.0.dylib'),
                                   (homebrew, prefix + 'libopus.0.dylib'),
                                   (qt, prefix + QTCORE)])
        self.assertEqual(missing, [])

    def test_relink_reports_a_library_absent_from_the_cache(self):
        self.assertEqual(macos_bundle.plan_relink(self.app, [RNNOISE]), ([], [RNNOISE]))

    def test_verify_rejects_a_build_machine_path_even_if_it_exists(self):
        self.add('Frameworks/librnnoise.0.dylib')
        outside = self.root / 'librnnoise.0.dylib'
        outside.touch()
        self.assertEqual(self.unresolved([RNNOISE, str(outside)]), [RNNOISE, str(outside)])

    def test_verify_resolves_bundled_and_system_links(self):
        self.add('Frameworks/libwebp.7.dylib')
        self.add('Frameworks/libsharpyuv.0.dylib')
        plugin = self.add('PlugIns/imageformats/libqwebp.dylib')
        self.assertEqual(self.unresolved([
            '@executable_path/../Frameworks/libwebp.7.dylib',
            '@loader_path/../../Frameworks/libwebp.7.dylib',
            '@rpath/libsharpyuv.0.dylib',
            '/usr/lib/libSystem.B.dylib',
        ], ['@loader_path/../../Frameworks'], plugin), [])

    def test_verify_searches_the_main_binary_rpaths(self):
        library = self.add('Frameworks/libwebp.7.dylib')
        self.add('Frameworks/libsharpyuv.0.dylib')
        self.commands[self.main] = ([], ['@executable_path/../Frameworks'])
        self.assertEqual(self.unresolved(['@rpath/libsharpyuv.0.dylib'], binary=library), [])

    def test_verify_rejects_missing_and_outside_rpath_links(self):
        (self.root / 'lib').mkdir()
        (self.root / 'lib/libfoo.dylib').touch()
        deps = ['@rpath/libfoo.dylib', '@executable_path/../Frameworks/libgone.dylib']
        self.assertEqual(self.unresolved(deps, [str(self.root / 'lib'), '/usr/lib/swift']), deps)

    def test_verify_does_not_lend_the_main_rpaths_to_helpers(self):
        self.add('Frameworks/libwebp.7.dylib')
        helper = self.add('Helpers/TelegramWidgetHelper')
        self.commands[self.main] = ([], ['@executable_path/../Frameworks'])
        self.assertEqual(self.unresolved(['@rpath/libwebp.7.dylib'], binary=helper),
                         ['@rpath/libwebp.7.dylib'])

    def test_verify_requires_the_cocoa_plugin(self):
        plugin = self.app / macos_bundle.COCOA
        plugin.parent.mkdir(parents=True)
        with mock.patch.object(macos_bundle, 'load_commands', return_value=([], [])):
            self.assertEqual(macos_bundle.verify(self.app), 1)
            plugin.touch()
            self.assertEqual(macos_bundle.verify(self.app), 1, 'an empty file is no plugin')
            self.add(macos_bundle.COCOA.removeprefix('Contents/'))
            self.assertEqual(macos_bundle.verify(self.app), 0)

    def test_verify_rejects_the_upstream_identifier(self):
        self.add(macos_bundle.COCOA.removeprefix('Contents/'))
        with mock.patch.object(macos_bundle, 'load_commands', return_value=([], [])):
            self.assertEqual(macos_bundle.verify(self.app), 0)
            self.write_info('com.tdesktop.Telegram')
            self.assertEqual(macos_bundle.verify(self.app), 1)

    def test_verify_rejects_empty_files_and_links_out_of_the_app(self):
        (self.add('Frameworks/libreal.dylib').parent / 'libempty.dylib').touch()
        outside = self.root / 'libout.dylib'
        outside.write_bytes(bytes.fromhex('cffaedfe'))
        (self.app / 'Contents/Frameworks/libout.dylib').symlink_to(outside)
        prefix = '@executable_path/../Frameworks/'
        self.assertEqual(self.unresolved([prefix + 'libreal.dylib', prefix + 'libempty.dylib',
                                          prefix + 'libout.dylib']),
                         [prefix + 'libempty.dylib', prefix + 'libout.dylib'])

    def test_verify_rejects_absolute_rpaths_into_the_app(self):
        self.add('Frameworks/libfoo.dylib')
        self.assertEqual(self.unresolved(['@rpath/libfoo.dylib'],
                                         [str(self.app / 'Contents/Frameworks')]),
                         ['@rpath/libfoo.dylib'])

    def test_the_data_volume_is_not_a_system_path(self):
        self.add('Frameworks/librnnoise.0.dylib')
        path = '/System/Volumes/Data' + RNNOISE
        self.assertEqual(self.unresolved([path]), [path])
        self.assertEqual(macos_bundle.plan_relink(self.app, [path])[0],
                         [(path, '@executable_path/../Frameworks/librnnoise.0.dylib')])

    def test_verify_accepts_the_system_swift_runtime(self):
        self.assertEqual(self.unresolved(['@rpath/libswiftCore.dylib'], ['/usr/lib/swift']), [])
        compatibility = '@rpath/libswiftCompatibilitySpan.dylib'
        self.assertEqual(self.unresolved([compatibility], ['/usr/lib/swift']), [compatibility])


if __name__ == '__main__':
    unittest.main()
