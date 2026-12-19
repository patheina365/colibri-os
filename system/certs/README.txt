roots.pem: the root certificates Colibri trusts for HTTPS (the public Mozilla/macOS list, PEM).
One file for the whole system: Linux programs (Python, Java, curl ...) find it at their usual places
(/etc/ssl/cert.pem, /etc/ssl/certs/ca-certificates.crt -- kernel/linux.c). Refresh: copy /etc/ssl/cert.pem of a Mac.
