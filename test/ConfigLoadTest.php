<?php

/**
 * Gene Application::load() cache_easy semantics (plan/framework-review-2026-12.md):
 *  - a failed import does not commit mtime as success (warning once, retry on mtime change);
 *  - a successful import reloads only on mtime change;
 *  - cache_easy is bounded (GENE_FILE_CACHE_EASY_MAX) with oldest-idle eviction.
 */
class ConfigLoadTest
{
    public static $hits = 0;
    private $dir;

    public function __construct()
    {
        echo "=== Gene Application::load Test Suite ===\n\n";
        $this->dir = sys_get_temp_dir() . DIRECTORY_SEPARATOR . 'gene_cl_' . getmypid() . '_' . mt_rand();
        @mkdir($this->dir);
    }

    private function check($cond, $msg)
    {
        echo ($cond ? "✓ " : "✗ ") . $msg . "\n";
    }

    private function load($file, $validity = -1)
    {
        $warnings = 0;
        set_error_handler(function ($no, $str) use (&$warnings) {
            if (strpos($str, 'Unable to load') !== false) $warnings++;
            return true;
        });
        \Gene\Application::getInstance()->load($file, $this->dir, $validity);
        restore_error_handler();
        return $warnings;
    }

    public function testFailureNotCommitted()
    {
        echo "Testing failure / recovery:\n";
        $f = 'late.php';
        $path = $this->dir . DIRECTORY_SEPARATOR . $f;
        $w = $this->load($f) + $this->load($f);
        $this->check($w === 1, "missing file warns once across repeated loads (got $w)");

        file_put_contents($path, '<?php \ConfigLoadTest::$hits++;');
        touch($path, time() - 100);
        clearstatcache();
        self::$hits = 0;
        $w = $this->load($f);
        $this->check(self::$hits === 1 && $w === 0, "file appearing after a failure is imported (hits=" . self::$hits . ")");

        $this->load($f);
        $this->check(self::$hits === 1, "unchanged mtime does not re-import");

        touch($path, time() - 50);
        clearstatcache();
        $this->load($f);
        $this->check(self::$hits === 2, "mtime change re-imports (hits=" . self::$hits . ")");

        unlink($path);
        clearstatcache();
        $w = $this->load($f);
        $this->check($w === 1, "vanished file after success warns again (got $w)");
        $w = $this->load($f);
        $this->check($w === 0, "repeated failure on same mtime is throttled");

        file_put_contents($path, '<?php \ConfigLoadTest::$hits++;');
        touch($path, time() - 50);
        clearstatcache();
        $this->load($f);
        $this->check(self::$hits === 3, "restored file with the previously successful mtime re-imports (hits=" . self::$hits . ")");
        @unlink($path);
        echo "\n";
    }

    public function testBounded()
    {
        echo "Testing cache_easy bound:\n";
        set_error_handler(function () { return true; });
        for ($i = 0; $i < 4200; $i++) {
            \Gene\Application::getInstance()->load("missing_$i.php", $this->dir, 10);
        }
        restore_error_handler();
        $items = (new \Gene\Memory())->stats()['cache_easy_items'] ?? -1;
        $this->check($items > 0 && $items <= 4096, "cache_easy_items bounded (got $items)");
        echo "\n";
    }

    public function runAllTests()
    {
        $this->testFailureNotCommitted();
        $this->testBounded();
        @rmdir($this->dir);
        echo "=== Application::load Test Suite Complete ===\n";
    }
}

if (basename(__FILE__) === basename($_SERVER['SCRIPT_NAME'])) {
    (new ConfigLoadTest())->runAllTests();
}
