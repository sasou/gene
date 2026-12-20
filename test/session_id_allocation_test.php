<?php
$session = new Gene\Session(['driver' => 'memory', 'auto_cookie' => false]);
foreach (['', str_repeat('p', 300)] as $prefix) {
    $session->session_prefix = $prefix;
    $id = str_repeat('Ab_9-', 6);
    $session->setSessionId($id);
    $snapshot = $session->session_id;
    $session->setSessionId(str_repeat('z', 32));
    if ($snapshot !== $prefix . $id || $session->getSessionId() !== str_repeat('z', 32)
        || $session->session_id !== $prefix . str_repeat('z', 32)) {
        throw new RuntimeException('Session ID snapshot or prefix mismatch');
    }
}
