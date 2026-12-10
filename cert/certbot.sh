#!/bin/bash

set -euo pipefail

CERTBOT="/snap/bin/certbot"

usage() {
    echo "Usage: $0 <ip-address> [command]"
    echo ""
    echo "Commands:"
    echo "  create   Test and issue a trusted certificate (default)"
    echo "  test     Test certificate issuance using staging"
    echo "  renew    Renew certificate if required"
    echo "  info     Display certificate information"
    echo "  jks      Export certificate to Java KeyStore"
    echo ""
    echo "Example:"
    echo "  $0 194.104.94.83 create"
    exit 1
}

echo "************************************************"
echo "* Cornelia Web Server - Certificate Manager    *"
echo "* (c) CrazedoutSoft                            *"
echo "************************************************"

[[ $# -ge 1 && $# -le 2 ]] || usage

IP="$1"
COMMAND="${2:-create}"
CERT_DIR="/etc/letsencrypt/live/$IP"

# Validate IPv4 address
validate_ip() {
    local ip="$1"
    local part
    local -a parts

    [[ "$ip" =~ ^[0-9]{1,3}(\.[0-9]{1,3}){3}$ ]] || return 1

    IFS='.' read -ra parts <<< "$ip"

    for part in "${parts[@]}"; do
        (( 10#$part <= 255 )) || return 1
    done
}

if ! validate_ip "$IP"; then
    echo "ERROR: Invalid IPv4 address: $IP"
    exit 1
fi

if [[ ! -x "$CERTBOT" ]]; then
    echo "ERROR: Certbot is not installed."
    echo "Install using:"
    echo "  sudo snap install --classic certbot"
    exit 1
fi

COMMON_ARGS=(
    certonly
    --standalone
    --preferred-profile shortlived
    --key-type rsa
    --rsa-key-size 2048
    --ip-address "$IP"
)

check_port() {
    if [[ -n "$(sudo ss -H -ltn 'sport = :80')" ]]; then
        echo "ERROR: Port 80 is already in use."
        echo "Stop your HTTP server before continuing."
        exit 1
    fi
}

test_certificate() {
    echo ""
    echo "Testing certificate issuance for $IP..."

    sudo "$CERTBOT" "${COMMON_ARGS[@]}" --dry-run

    echo "Certificate test successful."
}

create_certificate() {
    check_port
    test_certificate

    echo ""
    echo "Requesting trusted certificate for $IP..."

    sudo "$CERTBOT" "${COMMON_ARGS[@]}" \
        --cert-name "$IP" \
        --keep-until-expiring

    echo ""
    echo "Certificate successfully obtained."
    show_certificate
}

renew_certificate() {
    echo "Checking certificate renewal for $IP..."

    sudo "$CERTBOT" renew --cert-name "$IP"
}

show_certificate() {
    if ! sudo test -f "$CERT_DIR/cert.pem"; then
        echo "ERROR: Certificate not found."
        exit 1
    fi

    echo ""
    echo "Certificate information:"
    echo "----------------------------------------"

    sudo openssl x509 \
        -in "$CERT_DIR/cert.pem" \
        -noout \
        -subject \
        -issuer \
        -dates \
        -ext subjectAltName

    echo ""
    echo "Certificate: $CERT_DIR/fullchain.pem"
    echo "Private key: $CERT_DIR/privkey.pem"
}

create_jks() {
    if ! sudo test -f "$CERT_DIR/cert.pem"; then
        echo "ERROR: Certificate not found."
        exit 1
    fi

    if ! command -v keytool >/dev/null 2>&1; then
        echo "ERROR: Java keytool not found."
        exit 1
    fi

    if [[ -e "$IP.p12" || -e "$IP.jks" ]]; then
        echo "ERROR: Output keystore already exists."
        exit 1
    fi

    umask 077

    echo "Creating PKCS12 keystore..."

    sudo openssl pkcs12 -export \
        -in "$CERT_DIR/cert.pem" \
        -inkey "$CERT_DIR/privkey.pem" \
        -certfile "$CERT_DIR/chain.pem" \
        -out "$IP.p12" \
        -name server

    echo "Creating Java KeyStore..."

    sudo keytool -importkeystore \
        -srckeystore "$IP.p12" \
        -srcstoretype PKCS12 \
        -destkeystore "$IP.jks" \
        -deststoretype JKS \
        -alias server

    sudo chmod 600 "$IP.p12" "$IP.jks"

    echo ""
    echo "Created:"
    echo "  $IP.p12"
    echo "  $IP.jks"
}

case "$COMMAND" in
    create)
        create_certificate
        ;;
    test)
        check_port
        test_certificate
        ;;
    renew)
        renew_certificate
        ;;
    info)
        show_certificate
        ;;
    jks)
        create_jks
        ;;
    *)
        usage
        ;;
esac

echo ""
echo "Done."
