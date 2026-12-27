FROM python:3.12-slim

ENV PYTHONDONTWRITEBYTECODE=1 PYTHONUNBUFFERED=1
WORKDIR /app

COPY platform/requirements.txt /app/requirements.txt
RUN pip install --no-cache-dir -r /app/requirements.txt \
    && useradd --system --uid 10001 --home-dir /nonexistent --shell /usr/sbin/nologin opticraft \
    && mkdir -p /data \
    && chown opticraft:opticraft /data

COPY platform/ /app/
USER opticraft
EXPOSE 8000
CMD ["uvicorn", "app:app", "--host", "0.0.0.0", "--port", "8000", "--proxy-headers", "--forwarded-allow-ips=172.30.0.0/24", "--ws-max-size", "1024", "--ws-ping-interval", "20", "--ws-ping-timeout", "20"]
